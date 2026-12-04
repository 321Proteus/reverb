/**
 * @file writer.cpp
 * @brief Extraction of the structs one function builds, see writer.hpp.
 */
#include "writer.hpp"
#include "collector.hpp"
#include "layout.hpp"
#include "lower.hpp"
#include "core/log.hpp"
#include "cxx/rtti/abi.hpp"
#include "cxx/vtable/apply.hpp"
#include "cxx/vtable/hexrays.hpp"
#include "db/read.hpp"
#include "db/segments.hpp"
#include "db/types.hpp"
#include "db/type_name.hpp"
#include "decomp/call.hpp"
#include <algorithm>
#include <map>
#include <memory>
#include <set>
#include <typeinf.hpp>
#include <utility>

namespace rv::vst3 {

namespace {

/**
 * @brief A `PFactoryInfo` embedded in a class object: where it sits in the lvar
 * @c root
 */
struct embed_hint_t {
	int root;
	int64 base_off;
	const char* type;
};

/**
 * @brief Rebuilds a char array written as immediates: the bytes of every NUM
 * store that overlaps `[foff, foff + sz)`
 *
 * @param stores   Collected stores
 * @param root     lvar the array lives in
 * @param foff     Offset of the array
 * @param sz       Size of the array
 * @param out      Receives the string
 * @param last_ea  Receives the address of the last contributing store
 * @return false if a byte is unknown, the string is not terminated or not text
 */
bool string_image(const std::vector<store_t>& stores, int root, int64 foff,
	int sz, qstring& out, ea_t& last_ea) {
	last_ea = BADADDR;
	if (sz <= 0 || inf_is_be()) return false;
	std::vector<int> img(sz, -1);

	for (const store_t& s : stores) {
		if (s.loc.var != root || s.loc.off >= foff + sz ||
			s.loc.off + s.size <= foff)
			continue;

		const bool known =
			!s.is_or && (s.val.t == val_t::NUM || s.val.t == val_t::STR);
		if (known) last_ea = s.ea;

		for (int i = 0; i < s.size; i++) {
			const int64 at = s.loc.off + i - foff;
			if (at < 0 || at >= sz) continue;

			int b = -1;
			if (known) {
				if (s.val.t == val_t::STR)
					b = i < int(s.val.str.length()) ? uchar(s.val.str[i]) : 0;
				else if (s.val.raw_len > 0)
					b = (i < s.val.raw_len) ? s.val.raw[i] : -1;

				else if (i < 8)
					b = int((s.val.num >> (8 * i)) & 0xFF);

				else if (!s.val.num)
					b = 0;
			}

			img[at] = b;
		}
	}

	out.clear();
	for (int i = 0; i < sz; i++) {
		if (img[i] < 0) return false; // unknown byte before the terminator
		if (img[i] == 0) return out.length() >= 1 && is_text(out);
		out += char(img[i]);
	}
	return false; // not terminated
}

/**
 * @brief Whether @p col copied a string to `root + off`
 */
bool has_copy(const factory_collector_t& col, int root, int64 off) {
	for (const store_t& c : col.copies)
		if (c.loc.var == root && c.loc.off == off) return true;
	return false;
}

/**
 * @brief The collected stores, plus what only the layout can turn into stores:
 * strings written as immediates and the copies of fields of @p h
 */
std::vector<store_t> stores_for(const factory_collector_t& col,
	const layout_t& layout, const factory_struct_t& h) {
	std::vector<store_t> out = col.stores;

	for (const field_desc_t& f : layout.fields) {
		const int64 foff = h.base_off + f.off;

		// A field written with runtime values, like the cid byte by
		// byte, would otherwise look unwritten
		// unless a constant covers it, e.g. a cid lowered from the arguments
		// of a constructor whose byte copies were inlined
		bool known = false;
		store_t pieces;
		for (const store_t& s : col.stores) {
			if (s.loc.var == h.root && !s.is_or && s.val.t != val_t::UNKNOWN &&
				s.loc.off <= foff && s.loc.off + s.size >= foff + f.sz)
				known = true;
			if (s.loc.var != h.root || s.is_or || s.val.t != val_t::UNKNOWN ||
				s.loc.off < foff || s.loc.off + s.size > foff + f.sz)
				continue;
			if (pieces.ea == BADADDR) pieces.ea = s.ea;
			pieces.size += s.size;
		}
		if (!known && pieces.size >= f.sz) {
			pieces.loc = loc_t{ h.root, foff };
			pieces.size = f.sz;
			out.push_back(std::move(pieces));
		}

		if (f.kind == F_STR && !has_copy(col, h.root, foff)) {
			qstring str;
			ea_t ea;
			if (string_image(col.stores, h.root, foff, f.sz, str, ea)) {
				store_t s = num_store(loc_t{ h.root, foff }, f.sz, 0, ea);
				s.val.t = val_t::STR;
				s.val.str = str;
				out.push_back(std::move(s));
			}
		}

		for (const store_t& c : col.copies) {
			if (c.loc.var != h.root || c.loc.off != foff) continue;
			out.push_back(c);
			out.back().size = f.sz;
		}
	}
	return out;
}

/**
 * @brief Where @p h lives, for the log: a global address, `frame+N` or `varN+M`
 */
qstring base_str(const factory_struct_t& h) {
	qstring s;
	if (h.root == GLOBAL_ROOT) s.sprnt("%a", ea_t(h.base_off));
	else if (h.root == FRAME_ROOT)
		s.sprnt("frame%+lld", (long long)h.base_off);
	else
		s.sprnt("var%d%+lld", h.root, (long long)h.base_off);
	return s;
}

/**
 * @brief Resolves the fields of @p h from the stores of @p col
 */
void resolve(const factory_collector_t& col, const layout_t& layout,
	factory_struct_t& h) {
	resolve_fields(
		layout.fields, h, stores_for(col, layout, h), inf_is_64bit());
}

/**
 * @brief The blocks around each store and call of a function, outermost first
 */
struct block_paths_t : public ctree_visitor_t {
	std::map<ea_t, std::vector<const citem_t*>> paths;

	block_paths_t() : ctree_visitor_t(CV_PARENTS) {}

	int idaapi visit_expr(cexpr_t* e) override {
		if ((e->op != cot_asg && e->op != cot_call) || e->ea == BADADDR ||
			paths.count(e->ea) != 0)
			return 0;

		std::vector<const citem_t*> p;
		for (const citem_t* it : parents)
			if (it != nullptr && it->op == cit_block) p.push_back(it);
		paths.emplace(e->ea, std::move(p));
		return 0;
	}

	/**
	 * @brief Whether the store at @p s runs on the way to the one at @p c: it
	 * sits in a block around @p c, not in a branch of its own
	 *
	 * A store not found here, from an inlined callee, is on every path.
	 */
	bool on_path(ea_t s, ea_t c) const {
		auto ps = paths.find(s), pc = paths.find(c);
		if (ps == paths.end() || pc == paths.end()) return true;

		const auto &a = ps->second, &b = pc->second;
		return a.size() <= b.size() &&
			   std::equal(a.begin(), a.end(), b.begin());
	}
};

/** @brief The text of a string store or copy */
bool store_text(const store_t& s, qstring& out) {
	if (s.val.t == val_t::STR) {
		out = s.val.str;
		return true;
	}
	return s.val.t == val_t::ADDR && read_utf8(s.val.ea, out);
}

/**
 * @brief The category strings written to @p h, one store each
 */
std::vector<std::pair<qstring, ea_t>> category_stores(
	const factory_collector_t& col, const factory_struct_t& h, int64 cat_off) {
	std::vector<std::pair<qstring, ea_t>> out;

	for (const auto* v : { &col.copies, &col.stores })
		for (const store_t& s : *v) {
			qstring t;
			if (s.loc.var != h.root || s.loc.off != h.base_off + cat_off ||
				!store_text(s, t) || !is_known_category(t))
				continue;

			bool dup = false;
			for (const auto& [o, ea] : out)
				dup |= o == t;
			if (!dup) out.emplace_back(t, s.ea);
		}
	return out;
}

/**
 * @brief Finds the `PClassInfo2` structs by their `cardinality` store
 *
 * `cardinality` is `kManyInstances` in practice, which makes it the magic. A
 * plain `INT_MAX` store is rejected when the category is not a constant string.
 *
 * Classes written to the same place in different branches, such as the `info`
 * argument of `getClassInfo` (DPF), are split by their category store: each
 * keeps the stores on the way to it.
 */
void find_class_infos(
	const factory_collector_t& col, std::vector<factory_struct_t>& out) {

	layout_t layout;
	if (!class_info_layout(layout)) return;
	const int64 card_off = layout.find("cardinality")->off;
	const int64 cat_off = layout.find("category")->off;

	std::set<std::pair<int, int64>> seen;
	std::unique_ptr<block_paths_t> blocks;

	for (const store_t& m : col.stores) {
		if (m.is_or || m.val.t != val_t::NUM || m.size < 4 ||
			uint32(m.val.num) != MANY_INSTANCES)
			continue;

		factory_struct_t h;
		h.type = "PClassInfo2";
		h.root = m.loc.var;
		h.base_off = m.loc.off - card_off;
		if (!seen.insert({ h.root, h.base_off }).second) continue;

		rv_log("  cardinality store at %a: PClassInfo2 at %s", m.ea,
			base_str(h).c_str());

		const auto cats = category_stores(col, h, cat_off);
		if (cats.size() > 1 && col.cf != nullptr) {
			if (blocks == nullptr) {
				blocks = std::make_unique<block_paths_t>();
				blocks->apply_to(&const_cast<cfunc_t*>(col.cf)->body, nullptr);
			}

			for (const auto& [cat, ea] : cats) {
				factory_collector_t sub = col;
				auto keep = [&](std::vector<store_t>& v) {
					v.erase(std::remove_if(v.begin(), v.end(),
								[&](const store_t& s) {
									return !blocks->on_path(s.ea, ea);
								}),
						v.end());
				};
				keep(sub.stores);
				keep(sub.copies);

				factory_struct_t b = h;
				resolve(sub, layout, b);

				qstring got;
				if (!str_field(b, "category", got) || got != cat) {
					rv_log("  -> branch of \"%s\" at %a: category not resolved",
						cat.c_str(), ea);
					continue;
				}
				rv_log("  -> branch of \"%s\" at %a", cat.c_str(), ea);
				out.push_back(std::move(b));
			}
			continue;
		}

		resolve(col, layout, h);

		// Rejects a plain INT_MAX stored in the same function
		qstring category;
		if (!str_field(h, "category", category) || category.empty()) {
			rv_log("  -> rejected: category is not a constant string");
			continue;
		}
		out.push_back(std::move(h));
	}
}

/**
 * @brief Links the class infos in globals to the create function stored
 * beside their copy, as JUCE 8 fills its class table:
 *
 *     qmemcpy(classEntries, &componentClass, sizeof(...));  // PClassInfo2
 *     ...                                                   // PClassInfoW
 *     qword_13306B0 = &lambda::_FUN;     // createFunction, +1136
 *
 * The create function is the nearest code address stored after the copy.
 */
void link_entries(const factory_collector_t& col, int info_size,
	std::vector<factory_struct_t>& out) {
	constexpr int64 MAX_ENTRY = 4096;

	for (factory_struct_t& h : out) {
		if (h.root != GLOBAL_ROOT || h.create != BADADDR) continue;

		for (const store_t& c : col.copies) {
			if (c.loc.var != GLOBAL_ROOT || c.val.t != val_t::ADDR ||
				c.val.ea != ea_t(h.base_off))
				continue;

			const store_t* best = nullptr;
			for (const store_t& s : col.stores) {
				const int64 d = s.loc.off - c.loc.off;
				if (s.loc.var != GLOBAL_ROOT || s.val.t != val_t::ADDR ||
					d < info_size || d >= MAX_ENTRY || !is_code_addr(s.val.ea))
					continue;
				if (best == nullptr || s.loc.off < best->loc.off) best = &s;
			}
			if (best == nullptr) continue;

			h.create = best->val.ea;
			h.create_site = best->ea;
			rv_log("  class info %a copied to %a, create function %a at +%lld",
				ea_t(h.base_off), ea_t(c.loc.off), h.create,
				(long long)(best->loc.off - c.loc.off));
			break;
		}
	}
}

/**
 * @brief Finds the `PFactoryInfo` structs by the string copies of `vendor`,
 * `url` and `email` at fixed distances
 *
 * `PFactoryInfo` has no magic, but three strings at fixed distances are rare.
 * The strings of consecutive `PClassInfo2`s can line up the same way, so
 * anything inside the class infos found so far (@p out) doesn't count.
 */
void find_factory_infos(
	const factory_collector_t& col, std::vector<factory_struct_t>& out) {

	layout_t classes;
	if (!class_info_layout(classes)) return;

	layout_t layout;
	if (!factory_info_layout(layout)) return;
	const int64 url_off = layout.find("url")->off;
	const int64 email_off = layout.find("email")->off;

	const std::vector<factory_struct_t> known = out;
	const auto in_class = [&](const store_t& c) {
		for (const factory_struct_t& k : known)
			if (k.root == c.loc.var && c.loc.off >= k.base_off &&
				c.loc.off < k.base_off + classes.size)
				return true;
		return false;
	};

	std::set<std::pair<int, int64>> seen;

	for (const store_t& c : col.copies) {
		if (in_class(c) || !has_copy(col, c.loc.var, c.loc.off + url_off) ||
			!has_copy(col, c.loc.var, c.loc.off + email_off) ||
			!seen.insert({ c.loc.var, c.loc.off }).second)
			continue;

		factory_struct_t h;
		h.type = "PFactoryInfo";
		h.root = c.loc.var;
		h.base_off = c.loc.off;

		rv_log("  PFactoryInfo at %s", base_str(h).c_str());
		resolve(col, layout, h);

		qstring vendor, url, email;
		str_field(h, "vendor", vendor);
		str_field(h, "url", url);
		str_field(h, "email", email);
		if (!plausible_factory_info(vendor, url, email)) {
			rv_log(
				"  -> rejected: the strings do not read like a factory info");
			continue;
		}
		out.push_back(std::move(h));
	}
}

/**
 * @brief Finds the classes whose object embeds a `PFactoryInfo`, from the
 * vtable stores of @p cf and the type of the class
 */
std::vector<embed_hint_t> get_embedded(cfunc_t* cf) {
	std::vector<embed_hint_t> out;

	tinfo_t info;
	if (!info.get_named_type(nullptr, vst3_type("PFactoryInfo").c_str()))
		return out;

	vtbl::store_finder_t vf;
	vf.apply_to(&cf->body, nullptr);

	for (const auto& h : vf.hits) {
		if (h.this_offset) continue;

		rtti::class_info ci;
		if (!rtti::parse_rtti(h.vtable_ea, &ci)) continue;

		const tinfo_t cls = find_class_type(ci.name);
		if (cls.empty()) continue; // no til for this framework

		int64 off;
		if (!find_embedded(cls, info, 0, off)) continue;

		rv_log("  %s keeps PFactoryInfo at +0x%llX", ci.name.c_str(),
			(unsigned long long)off);
		out.push_back({ h.var_idx, off, "PFactoryInfo" });
	}
	return out;
}

} // namespace

std::vector<factory_struct_t> extract_factory_structs(cfunc_t* cf) {
	std::vector<factory_struct_t> out;
	if (cf == nullptr) return out;

	factory_collector_t col(cf);
	col.inline_calls = true;
	col.apply_to(&cf->body, nullptr);

	call_collector_t cc;
	cc.apply_to(&cf->body, nullptr);

	rv_log("Factory scan %a: %u foldable stores, %u string copies, %u calls",
		cf->entry_ea, unsigned(col.stores.size()), unsigned(col.copies.size()),
		unsigned(cc.calls.size()));

	lower_call_args(col, cc.calls);

	bool have_info = false;
	for (const embed_hint_t& e : get_embedded(cf)) {
		layout_t layout;
		if (!factory_info_layout(layout)) continue;

		factory_struct_t h;
		h.type = e.type;
		h.root = e.root;
		h.base_off = e.base_off;

		resolve(col, layout, h);
		out.push_back(std::move(h));
		have_info = true;
	}

	find_class_infos(col, out);
	if (layout_t cls; class_info_layout(cls)) link_entries(col, cls.size, out);
	if (have_info) return out;

	// anchor fallback
	const size_t n = out.size();
	find_factory_infos(col, out);
	if (out.size() != n) return out;

	// A PFactoryInfo on the stack, split into one lvar per member
	factory_collector_t frame(cf);
	frame.stores = frame_view(cf, col.stores);
	frame.copies = frame_view(cf, col.copies);
	find_factory_infos(frame, out);
	return out;
}

bool str_field(const factory_struct_t& s, const char* f, qstring& out) {
	auto it = s.fields.find(f);

	if (it == s.fields.end()) return false;
	const val_t& v = it->second.v;

	if (v.t == val_t::STR) {
		out = v.str;
		return true;
	}
	return v.t == val_t::ADDR && read_utf8(v.ea, out);
}

bool num_field(const factory_struct_t& s, const char* f, uint64& out) {
	bool have = false;
	out = 0;

	if (auto it = s.fields.find(f);
		it != s.fields.end() && it->second.v.t == val_t::NUM) {
		have = true;
		out = it->second.v.num;
	}
	if (auto ob = s.or_bits.find(f); ob != s.or_bits.end()) {
		have = true;
		out |= ob->second;
	}
	return have;
}

} // namespace rv::vst3

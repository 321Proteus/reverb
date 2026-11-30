/**
 * @file factory.cpp
 * @brief Extraction of `PFactoryInfo` and `PClassInfo2` from the factory
 * function.
 */
#include "factory.hpp"
#include "core/log.hpp"
#include "cxx/rtti/abi.hpp"
#include "cxx/vtable/apply.hpp"
#include "cxx/vtable/hexrays.hpp"
#include "db/read.hpp"
#include "db/types.hpp"
#include "db/type_name.hpp"
#include "decomp/call.hpp"
#include <bytes.hpp>
#include <cstring>
#include <map>
#include <set>
#include <typeinf.hpp>
#include <utility>

namespace rv::vst3 {

void tuid_from_longs(const uint32 (&l)[4], bool com, uchar (&out)[16]) {
	for (int w = 0; w < 4; w++)
		for (int k = 0; k < 4; k++)
			out[4 * w + k] = uchar(l[w] >> (24 - 8 * k));
	if (!com) return;
	std::swap(out[0], out[3]);
	std::swap(out[1], out[2]);
	std::swap(out[4], out[5]);
	std::swap(out[6], out[7]);
}

namespace {

/**
 * @brief `kManyInstances`, the `cardinality` that classes use in practice
 */
constexpr uint32 MANY_INSTANCES = 0x7FFFFFFF;

/**
 * @brief `PFactoryInfo` members that are resolved
 */
constexpr const char* FACTORY_INFO_MEMBERS[] = { "vendor", "url", "email",
	"flags" };

/**
 * @brief `PClassInfo2` members that are resolved
 */
constexpr const char* CLASS_INFO_MEMBERS[] = { "cid", "cardinality", "category",
	"name", "classFlags", "subCategories", "vendor", "version", "sdkVersion" };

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
 * @brief A store_collector_t that also records the stores to globals and the
 * globals the function refers to
 */
struct factory_collector_t : public store_collector_t {
	std::set<ea_t> globals; /**< Every global the function refers to */

	/**
	 * The 16 constant bytes a local held when it was passed to a call (call
	 * site, local), such as the cid temporary of the `PClassInfo2`
	 * constructor: `v2 = xmmword_X; PClassInfo2(&info, &v2, ...)`
	 */
	std::map<std::pair<ea_t, int>, val_t> wide_args;

	factory_collector_t(const cfunc_t* f) : store_collector_t(f) {}

	/**
	 * @brief The 16 constant bytes last stored at the start of local @p var
	 */
	bool wide_value(int var, val_t& out) const {
		if (auto w = wide_vars.find(var); w != wide_vars.end()) {
			out = w->second;
			return true;
		}

		// *(_OWORD *)v2 = xmmword_X, into a char array
		for (auto it = stores.rbegin(); it != stores.rend(); ++it) {
			if (it->loc.var != var || it->loc.off != 0) continue;
			if (it->is_or || it->val.t != val_t::NUM || it->val.raw_len < 16)
				return false;

			out = it->val;
			return true;
		}

		return false;
	}

	/**
	 * @brief Records the 16-byte values of the locals passed to @p call
	 */
	void snapshot_args(cexpr_t* call) {
		for (carg_t& a : *call->a) {
			const call_arg_t r = read_call_arg(&a);
			val_t v;
			if (r.k == call_arg_t::VAR && wide_value(r.var, v))
				wide_args[{ call->ea, r.var }] = v;
		}
	}

	/**
	 * @brief Tracks `v2 = xmmword_X` into a 16-byte local, which the stores
	 * leave out
	 */
	void track_wide_var(cexpr_t* e) {
		cexpr_t* lhs = strip_casts(e->x);
		if (lhs->op != cot_var) return;

		const int var = lhs->v.idx;
		val_t v;
		ea_t src;
		if (lhs->type.get_size() == 16 && const_load(e->y, src) &&
			read_const(src, 16, v))
			wide_vars[var] = v;
		else
			wide_vars.erase(var);
	}

	/**
	 * @brief Records the assignment @p e to the global @p lhs as a store
	 */
	void add_global_store(cexpr_t* e, cexpr_t* lhs) {
		const size_t sz = lhs->type.get_size();
		if (sz == BADSIZE) return;

		store_t s;
		s.loc = loc_t{ GLOBAL_ROOT, int64(lhs->obj_ea) };
		s.size = int(sz);
		s.val = value_of(e->y);
		s.ea = e->ea;
		s.text = expr_str(e, cf);

		ea_t src = BADADDR;
		if (s.val.t == val_t::UNKNOWN && const_load(e->y, src))
			read_const(src, s.size, s.val);

		stores.push_back(std::move(s));
	}

	int idaapi visit_expr(cexpr_t* e) override {

		if (e->op == cot_obj) globals.insert(e->obj_ea);
		if (e->op == cot_call && e->a != nullptr) snapshot_args(e);

		if (e->op == cot_asg) {
			cexpr_t* lhs = strip_casts(e->x);
			if (lhs->op == cot_obj) {
				add_global_store(e, lhs);
				return 0;
			}
			track_wide_var(e);
		}

		return store_collector_t::visit_expr(e);
	}

private:
	std::map<int, val_t> wide_vars; /**<local -> its constant */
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
static bool string_image(const std::vector<store_t>& stores, int root,
	int64 foff, int sz, qstring& out, ea_t& last_ea) {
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
 * @brief Finds the `PClassInfo2` structs by their `cardinality` store
 *
 * `cardinality` is `kManyInstances` in practice, which makes it the magic. A
 * plain `INT_MAX` store is rejected when the category is not a constant string.
 */
void find_class_infos(
	const factory_collector_t& col, std::vector<factory_struct_t>& out) {

	layout_t layout;
	if (!load_layout(
			vst3_type("PClassInfo2").c_str(), CLASS_INFO_MEMBERS, layout))
		return;
	const int64 card_off = layout.find("cardinality")->off;

	std::set<std::pair<int, int64>> seen;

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
 * @brief A NUM store of @p size raw bytes at @p at
 */
store_t raw_store(loc_t at, const uchar* raw, int size, ea_t ea) {
	store_t s = num_store(at, size, 0, ea);
	memcpy(s.val.raw, raw, size);
	s.val.raw_len = size;
	for (int i = 0; i < size && i < 8; i++)
		s.val.num |= uint64(raw[i]) << (8 * i);
	return s;
}

/**
 * @brief Whether the call arguments @p a rebuild an `FUID`: `f(&tmp, l1, l2,
 * l3, l4)`
 *
 * @param l Receives the four longs
 */
bool match_uid_builder(const std::vector<call_arg_t>& a, uint32 (&l)[4]) {
	if (a.size() != 5 || a[0].k != call_arg_t::VAR) return false;

	for (int i = 1; i < 5; i++)
		if (a[i].k != call_arg_t::NUM) return false;

	for (int i = 0; i < 4; i++)
		l[i] = uint32(a[i + 1].num);

	return true;
}

/**
 * @brief Whether @p ea holds a `PFactoryInfo` in data
 *
 * `vendor` is NUL-padded to its full width; a pointer to a bare string breaks
 * the check.
 */
bool looks_like_factory_info(ea_t ea, const layout_t& info) {
	const field_desc_t *vendor = info.find("vendor"), *url = info.find("url"),
					   *email = info.find("email"), *flags = info.find("flags");
	if (!vendor || !url || !email || !flags) return false;
	if (ea == BADADDR || !is_mapped(ea) || !is_mapped(ea + info.size - 1))
		return false;

	std::vector<uchar> b(info.size);
	if (get_bytes(b.data(), info.size, ea) != info.size) return false;

	const size_t n = strnlen((const char*)&b[vendor->off], vendor->sz);
	if (n == 0 || n == size_t(vendor->sz)) return false;
	for (size_t i = n; i < size_t(vendor->sz); i++)
		if (b[vendor->off + i] != 0) return false;

	return (b[url->off] != 0 || b[email->off] != 0) &&
		   get_dword(ea + flags->off) <= 0x1F; // kUnicode is the top flag
}

/**
 * @brief Turns a complete `PFactoryInfo` in data, passed to the factory
 * constructor or copied by an inlined one, into stores and copies
 */
void lower_factory_infos(factory_collector_t& col, const layout_t& info) {
	for (const ea_t ea : col.globals) {
		if (!looks_like_factory_info(ea, info)) continue;

		for (const field_desc_t& f : info.fields) {
			const loc_t at{ GLOBAL_ROOT, int64(ea + f.off) };
			if (f.kind == F_STR)
				col.copies.push_back(copy_of(at, ea + f.off, ea));
			else {
				store_t s = num_store(at, f.sz, 0, ea);
				if (read_const(ea + f.off, f.sz, s.val))
					col.stores.push_back(std::move(s));
			}
		}
	}
}

/**
 * @brief The category strings, which are fixed SDK constants
 */
constexpr const char* KNOWN_CATEGORIES[] = {
	"Audio Module Class",
	"Component Controller Class",
	"Test Class",
};

/**
 * @brief Whether @p a is one of #KNOWN_CATEGORIES
 */
bool is_known_category(const call_arg_t& a) {
	qstring s;
	if (a.k == call_arg_t::STR) s = a.str;
	else if (a.k == call_arg_t::OBJ) {
		if (!read_utf8(a.ea, s)) return false;
	} else
		return false;

	for (const char* k : KNOWN_CATEGORIES)
		if (s == k) return true;
	return false;
}

/**
 * @brief Whether argument @p a can fill field @p f
 */
bool fits(const field_desc_t& f, const call_arg_t& a) {
	if (f.kind == F_INT) return a.k == call_arg_t::NUM;
	if (f.kind == F_STR)
		return a.k == call_arg_t::STR || a.k == call_arg_t::OBJ;
	return false;
}

/**
 * @brief Turns a call of the `PClassInfo2` constructor into stores
 *
 * The constructor takes `(this, cid, cardinality, category, name, classFlags,
 * subCategories, vendor, version, sdkVersion)`. It is anchored on a known
 * category string, or on `kManyInstances`. A category anchor implies the
 * cardinality, as it may be a non-constant argument.
 *
 * After a category anchor, the arguments are matched to the fields in order
 * by kind: a constprop clone (`ctor.constprop.0`) drops the constant ones,
 * cardinality and the version strings, and keeps the order of the rest.
 *
 * @param col The collector that receives the stores
 * @param c   The call
 * @param cls Layout of `PClassInfo2`
 * @param uid The `FUID` in effect, or null
 * @param com Windows (`COM_COMPATIBLE`) TUID layout
 */
void lower_class_info(factory_collector_t& col, const call_t& c,
	const layout_t& cls, const uint32 (*uid)[4], bool com) {
	const std::vector<call_arg_t>& A = c.args;
	const size_t n = cls.fields.size();

	size_t card = 0, cat = 0; // positions in the layout
	while (card < n && cls.fields[card].name != "cardinality")
		card++;
	while (cat < n && cls.fields[cat].name != "category")
		cat++;
	if (card == n || cat == n || card + 1 != cat) return;

	// field position -> argument position
	std::vector<size_t> arg_of(n, SIZE_MAX);
	bool by_category = false;

	size_t at = 0;
	while (at < A.size() && !is_known_category(A[at]))
		at++;

	if (at < A.size()) {
		by_category = true;
		arg_of[cat] = at;

		// before it: this, cid and maybe cardinality, which may be a variable
		if (at < 2) return;
		if (at >= 3) arg_of[card] = at - 1;
		arg_of[card - 1] = at >= 3 ? at - 2 : at - 1;

		// after it, in order, skipping the fields it has no argument for; a
		// runtime value takes its field without filling it
		size_t f = cat + 1;
		for (size_t j = at + 1; j < A.size() && f < n; j++) {
			if (A[j].k != call_arg_t::NUM && A[j].k != call_arg_t::STR &&
				A[j].k != call_arg_t::OBJ) {
				f++;
				continue;
			}
			while (f < n && !fits(cls.fields[f], A[j]))
				f++;
			if (f < n) arg_of[f++] = j;
		}
	} else {
		size_t first = A.size(); // argument holding cid
		for (size_t j = card + 1; j < A.size(); j++)
			if (A[j].k == call_arg_t::NUM &&
				uint32(A[j].num) == MANY_INSTANCES) {
				first = j - card;
				break;
			}
		if (first == A.size() || first == 0 || first + n > A.size()) return;

		for (size_t i = 0; i < n; i++)
			arg_of[i] = first + i;
	}

	const call_arg_t& self = A[arg_of[0] - 1];
	loc_t base;
	if (self.k == call_arg_t::OBJ) base = loc_t{ GLOBAL_ROOT, int64(self.ea) };
	else if (self.k == call_arg_t::VAR)
		base = loc_t{ self.var, 0 };
	else
		return;

	for (size_t i = 0; i < n; i++) {
		const field_desc_t& f = cls.fields[i];
		const loc_t to{ base.var, base.off + f.off };

		if (arg_of[i] == SIZE_MAX) {
			if (f.name == "cardinality" && by_category)
				col.stores.push_back(num_store(to, f.sz, MANY_INSTANCES, c.ea));
			continue;
		}
		const call_arg_t& a = A[arg_of[i]];

		if (f.name == "cid") {
			uchar raw[16] = {};

			if (a.k == call_arg_t::OBJ) {
				if (get_bytes(raw, 16, a.ea) != 16) continue;

			} else if (a.k == call_arg_t::VAR) {
				auto w = col.wide_args.find({ c.ea, a.var });
				if (w != col.wide_args.end()) memcpy(raw, w->second.raw, 16);
				else if (uid != nullptr)
					tuid_from_longs(*uid, com, raw);
				else
					continue;
			} else
				continue;

			col.stores.push_back(raw_store(to, raw, 16, c.ea));

		} else if (f.name == "cardinality") {
			if (a.k == call_arg_t::NUM)
				col.stores.push_back(num_store(to, f.sz, a.num, c.ea));
			else if (by_category)
				col.stores.push_back(num_store(to, f.sz, MANY_INSTANCES, c.ea));

		} else if (f.kind == F_INT && a.k == call_arg_t::NUM)
			col.stores.push_back(num_store(to, f.sz, a.num, c.ea));

		else if (f.kind == F_STR && a.k == call_arg_t::OBJ)
			col.copies.push_back(copy_of(to, a.ea, c.ea));

		else if (f.kind == F_STR && a.k == call_arg_t::STR) {
			store_t s;
			s.loc = to;
			s.ea = c.ea;
			s.val.t = val_t::STR;
			s.val.str = a.str;
			s.size = int(a.str.length()) + 1;
			col.stores.push_back(std::move(s));
		}
	}
}

/**
 * @brief Whether @p vendor, @p url and @p email read like a `PFactoryInfo`
 *
 * Rejects strings that line up by chance: a URL as the vendor, a mangled name
 * as the URL, an email without `@`.
 */
bool plausible_factory_info(
	const qstring& vendor, const qstring& url, const qstring& email) {
	auto mangled = [](const qstring& s) {
		return strncmp(s.c_str(), "_Z", 2) == 0 ||
			   strncmp(s.c_str(), "St", 2) == 0 ||
			   strncmp(s.c_str(), "?", 1) == 0;
	};

	auto has = [](const qstring& s, const char* sub) {
		return strstr(s.c_str(), sub) != nullptr;
	};

	if (vendor.empty() || has(vendor, "://") || mangled(vendor)) return false;
	if (!url.empty() &&
		(mangled(url) || has(url, " ") || (!has(url, ".") && !has(url, "/"))))
		return false;

	return email.empty() || has(email, "@");
}

/**
 * @brief The text of a string argument: a literal, or a string in data
 */
bool str_arg(const call_arg_t& a, qstring& out) {
	if (a.k == call_arg_t::STR) {
		out = a.str;
		return true;
	}
	out.clear();
	return a.k == call_arg_t::OBJ && read_utf8(a.ea, out);
}

/**
 * @brief Turns a call of the `PFactoryInfo` constructor into copies and
 * stores
 *
 * The constructor takes `(this, vendor, url, email, flags)`, with three
 * strings and flags no higher than `kUnicode`.
 */
void lower_factory_info(
	factory_collector_t& col, const call_t& c, const layout_t& info) {
	const std::vector<call_arg_t>& A = c.args;
	if (A.size() != 5 || A[4].k != call_arg_t::NUM || A[4].num > 0x1F) return;

	qstring str[3];
	for (int i = 0; i < 3; i++)
		if (!str_arg(A[i + 1], str[i])) return;
	if (!plausible_factory_info(str[0], str[1], str[2])) return;

	loc_t base;
	if (A[0].k == call_arg_t::OBJ) base = loc_t{ GLOBAL_ROOT, int64(A[0].ea) };
	else if (A[0].k == call_arg_t::VAR)
		base = loc_t{ A[0].var, 0 };
	else
		return;

	static const char* const STRS[] = { "vendor", "url", "email" };
	for (int i = 0; i < 3; i++) {
		const field_desc_t* f = info.find(STRS[i]);
		if (f == nullptr) return;

		const loc_t at{ base.var, base.off + f->off };
		if (A[i + 1].k == call_arg_t::OBJ)
			col.copies.push_back(copy_of(at, A[i + 1].ea, c.ea));
		else {
			store_t s;
			s.loc = at;
			s.ea = c.ea;
			s.val.t = val_t::STR;
			s.val.str = str[i];
			col.copies.push_back(std::move(s));
		}
	}

	if (const field_desc_t* f = info.find("flags"))
		col.stores.push_back(num_store(
			loc_t{ base.var, base.off + f->off }, f->sz, A[4].num, c.ea));
	rv_log("  PFactoryInfo constructor called at %a", c.ea);
}

/**
 * @brief Lowers the calls of the function into stores
 *
 * Calls are in visit order, so the uid in effect is the last builder before
 * each constructor.
 */
void lower_call_args(
	factory_collector_t& col, const std::vector<call_t>& calls) {
	layout_t cls, info;
	const bool have_cls =
		load_layout(vst3_type("PClassInfo2").c_str(), CLASS_INFO_MEMBERS, cls);
	const bool have_info = load_layout(
		vst3_type("PFactoryInfo").c_str(), FACTORY_INFO_MEMBERS, info);
	const bool com = inf_get_filetype() == f_PE;

	uint32 uid[4] = {};
	bool have_uid = false;

	if (have_info) lower_factory_infos(col, info);

	for (const call_t& c : calls) {
		if (match_uid_builder(c.args, uid)) have_uid = true;
		if (have_info) lower_factory_info(col, c, info);
		if (have_cls)
			lower_class_info(col, c, cls, have_uid ? &uid : nullptr, com);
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
	if (!load_layout(
			vst3_type("PClassInfo2").c_str(), CLASS_INFO_MEMBERS, classes))
		return;

	layout_t layout;
	if (!load_layout(
			vst3_type("PFactoryInfo").c_str(), FACTORY_INFO_MEMBERS, layout))
		return;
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
		if (!load_layout(
				vst3_type(e.type).c_str(), FACTORY_INFO_MEMBERS, layout))
			continue;

		factory_struct_t h;
		h.type = e.type;
		h.root = e.root;
		h.base_off = e.base_off;

		resolve(col, layout, h);
		out.push_back(std::move(h));
		have_info = true;
	}

	find_class_infos(col, out);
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

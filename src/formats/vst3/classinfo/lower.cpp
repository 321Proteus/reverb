/**
 * @file lower.cpp
 * @brief Constructor calls lowered into stores, see lower.hpp.
 */
#include "lower.hpp"
#include "cid.hpp"
#include "layout.hpp"
#include "model.hpp"
#include "core/log.hpp"
#include "db/read.hpp"
#include "db/types.hpp"
#include <bytes.hpp>
#include <cstring>

namespace rv::vst3 {

namespace {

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

/** @brief The text of a string argument: a literal, or a string in data */
bool arg_text(const call_arg_t& a, qstring& out) {
	out.clear();
	if (a.k == call_arg_t::STR) {
		out = a.str;
		return true;
	}
	return a.k == call_arg_t::OBJ && read_utf8(a.ea, out);
}

/**
 * @brief Whether @p s reads as `PClassInfo2::subCategories`: empty, or `|`
 * separated plug types of the SDK (`Fx`, `Instrument|Synth`)
 */
bool is_subcategories(const qstring& s) {
	static const char* const TYPES[] = { "Fx", "Instrument", "Spatial",
		"Analyzer", "Delay", "Distortion", "Drum", "Dynamics", "EQ", "External",
		"Filter", "Generator", "Mastering", "Modulation", "Network", "Piano",
		"Pitch Shift", "Restoration", "Reverb", "Sampler", "Synth", "Tools",
		"Up-Downmix", "Surround", "Ambisonics", "Mono", "Stereo", "OnlyRT",
		"OnlyOfflineProcess", "NoOfflineProcess", "OnlyARA", "Vocals", "Center",
		"Multichannel" };

	size_t start = 0;
	while (start <= s.length()) {
		size_t end = s.find('|', start);
		if (end == qstring::npos) end = s.length();
		const qstring tok = s.substr(start, end);

		if (!tok.empty()) {
			bool known = false;
			for (const char* t : TYPES)
				known |= tok == t;
			if (!known) return false;
		}
		start = end + 1;
	}
	return true;
}

/**
 * @brief Whether @p a is one of the known category strings
 */
bool is_known_category(const call_arg_t& a) {
	qstring s;
	if (a.k == call_arg_t::STR) s = a.str;
	else if (a.k == call_arg_t::OBJ) {
		if (!read_utf8(a.ea, s)) return false;
	} else
		return false;

	return rv::vst3::is_known_category(s);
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
		size_t name = 0, subs = 0;
		while (name < n && cls.fields[name].name != "name")
			name++;
		while (subs < n && cls.fields[subs].name != "subCategories")
			subs++;

		size_t f = cat + 1;
		for (size_t j = at + 1; j < A.size() && f < n; j++) {
			if (A[j].k != call_arg_t::NUM && A[j].k != call_arg_t::STR &&
				A[j].k != call_arg_t::OBJ) {
				f++;
				continue;
			}

			// a clone that keeps the name inside passes the subcategories
			// right after the category: (this, cid, "Audio Module Class",
			// "Fx")
			qstring text;
			if (f <= name && subs < n && arg_text(A[j], text) &&
				is_subcategories(text))
				f = subs;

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
				if (!global_tuid(a.ea, com, raw)) continue;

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

} // namespace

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

void lower_call_args(
	factory_collector_t& col, const std::vector<call_t>& calls) {
	layout_t cls, info;
	const bool have_cls = class_info_layout(cls);
	const bool have_info = factory_info_layout(info);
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

} // namespace rv::vst3

/**
 * @file object.cpp
 * @brief Typing of the object a create function builds, see object.hpp.
 */
#include "object.hpp"
#include "iids.hpp"
#include "classinfo/cid.hpp"
#include "core/log.hpp"
#include "cxx/vtable.hpp"
#include "db/type_name.hpp"
#include "decomp/analysis.hpp"
#include "decomp/returns.hpp"
#include <array>
#include <bytes.hpp>
#include <cstring>
#include <map>
#include <set>
#include <typeinf.hpp>
#include <vector>

namespace rv::vst3 {

namespace {

/**
 * @brief REverb's own default prototype for a create function,
 * `FUnknown *f(void *context)`, as apply_class() wrote it
 *
 * @return Whether the function at @p ea still has exactly that prototype
 */
bool default_create_proto(ea_t ea) {
	const qstring unk = resolve_type(VST3_SCOPE, "FUnknown");
	if (unk.empty()) return false;

	tinfo_t t;
	func_type_data_t fi;
	if (!get_tinfo(&t, ea) || !t.get_func_details(&fi) || fi.size() != 1)
		return false;

	qstring n;
	return fi.rettype.is_ptr() &&
		   fi.rettype.get_pointed_object().get_type_name(&n) && n == unk;
}

/**
 * @brief What a host does with a `createInstance` result: queries it from
 * `FUnknown`, or uses it as the component or controller it asked for
 */
constexpr const char* HOST_IFACES[] = { "IPluginBase", "IComponent",
	"IAudioProcessor", "IEditController", "IEditController2" };

/**
 * @brief Whether @p name (short or qualified) is one of #HOST_IFACES
 */
bool host_iface(const qstring& name) {
	const size_t sep = name.rfind(':');
	const char* base = name.c_str() + (sep == qstring::npos ? 0 : sep + 1);
	for (const char* h : HOST_IFACES)
		if (streq(base, h)) return true;
	return false;
}

/**
 * @brief Types the return of the create function of @p r as the interface
 * pinned at the returned offset
 *
 * `createInstance` returns the object cast to an interface, a subobject:
 * `return (IAudioProcessor *)obj;` is `obj + 0xC0` with multiple inheritance.
 * With a nonzero offset the object local is typed `char *` too, so the
 * adjustment reads in bytes instead of scaled by the interface size.
 *
 * @param r      The class
 * @param ifaces Subobject offset -> interface pinned there
 */
void type_return(
	const class_rec_t& r, const std::map<sval_t, qstring>& ifaces) {
	cfuncptr_t cf = decompile_at(r.create, DECOMP_NO_WAIT | DECOMP_NO_CACHE);
	loc_t l;
	if (cf == nullptr || !return_loc(cf, l) || l.var < 0) {
		rv_log("  object of \"%s\": returned pointer not followed",
			r.name.c_str());
		return;
	}

	auto it = ifaces.find(sval_t(l.off));
	if (it == ifaces.end()) {
		rv_log(
			"  object of \"%s\": returns this+0x%llX, no interface typed there",
			r.name.c_str(), (uint64)l.off);
		return;
	}

	if (!host_iface(it->second)) {
		rv_log("  object of \"%s\": returns this+0x%llX, %s: kept FUnknown",
			r.name.c_str(), (uint64)l.off, it->second.c_str());
		return;
	}

	// A short name (RTTI base, queryInterface IID) or, from a vtable typed
	// before, a qualified one: both resolve in the scope
	const qstring iface = resolve_type(VST3_SCOPE, it->second.c_str());
	if (iface.empty()) {
		rv_log("  object of \"%s\": %s not declared", r.name.c_str(),
			it->second.c_str());
		return;
	}

	if (!default_create_proto(r.create)) return; // user's, or done already

	qstring d;
	d.sprnt("%s *f(void *context);", iface.c_str());
	if (!apply_definite_proto(r.create, d.c_str())) return;

	rv_log("  object of \"%s\": returns this+0x%llX -> %s *", r.name.c_str(),
		(uint64)l.off, iface.c_str());

	// Decompiled again with the new return type: lvar indices may move
	qstring label;
	label.sprnt("object of \"%s\"", r.name.c_str());
	type_return_base(r.create, label.c_str());
}

/**
 * @brief Whether the `<iface>_vtbl` type of @p iface fits in the vtable at @p
 * vt
 *
 * @param size Receives the size of the type in bytes, may be null
 */
bool vtbl_fits(const qstring& iface, ea_t vt, size_t* size = nullptr) {
	const qstring vtbl = resolve_type(VST3_SCOPE, (iface + "_vtbl").c_str());
	tinfo_t t;

	if (vtbl.empty() || !t.get_named_type(nullptr, vtbl.c_str()) ||
		!t.is_struct())
		return false;

	const size_t sz = t.get_size();
	if (sz == BADSIZE || sz == 0 || sz / ptr_size() > vtbl::extent(vt))
		return false;

	if (size != nullptr) *size = sz;

	return true;
}

/**
 * @brief The largest of the vtable types of @p names that fits the vtable at @p
 * vt, or empty
 */
qstring largest_fit(const std::vector<qstring>& names, ea_t vt) {
	qstring best;
	size_t best_size = 0;

	for (const qstring& n : names) {
		size_t sz;
		if (vtbl_fits(n, vt, &sz) && sz > best_size) {
			best = n;
			best_size = sz;
		}
	}

	return best;
}

/**
 * @brief The interface to pick for an RTTI vtable: the one with the largest
 * fitting base
 *
 * @param vt  Vtable address point
 * @param ci  RTTI of the vtable
 * @param why Explains an empty result
 */
qstring rtti_iface(ea_t vt, const rtti::class_info& ci, qstring& why) {
	std::vector<qstring> names;
	const qvector<qstring> bases = rtti::bases_at(ci, ci.sub_offset);

	for (const qstring& b : bases)
		names.push_back(rtti::short_name(b));

	const qstring best = largest_fit(names, vt);
	if (!best.empty() && best == rtti::short_name(ci.name)) {
		why = "vtable of the interface itself";
		return qstring();
	}

	if (best.empty()) {
		why = "no declared interface among RTTI bases (";
		for (size_t i = 0; i < bases.size(); i++)
			why.cat_sprnt("%s%s", i ? ", " : "", bases[i].c_str());
		why.append(")");
	}

	return best;
}

/**
 * @brief Collects the constants, objects and IID use of an `if` condition
 */
struct cond_consts_t : public ctree_visitor_t {
	const std::set<int>& iid_vars;
	std::set<uint64> q;
	std::set<uint32> d;
	std::vector<ea_t> objs;

	bool uses_iid = false;

	cond_consts_t(const std::set<int>& v)
		: ctree_visitor_t(CV_FAST), iid_vars(v) {}

	int idaapi visit_expr(cexpr_t* e) override {

		if (e->op == cot_var && iid_vars.count(e->v.idx) != 0) uses_iid = true;

		else if (e->op == cot_obj)
			objs.push_back(e->obj_ea);

		else if (e->op == cot_num) {
			const size_t sz = e->type.get_size();

			if (sz == 8) q.insert(e->numval());

			else if (sz != BADSIZE && sz <= 4)
				d.insert(uint32(e->numval()));
		}

		return 0;
	}
};

/**
 * @brief Finds the store `*obj = this + k`, giving the offset @c k of the
 * subobject
 */
struct obj_store_finder_t : public ctree_visitor_t {
	const std::set<int>& self_vars;
	const std::set<int>& obj_vars;
	bool found = false;
	sval_t k = 0;

	obj_store_finder_t(const std::set<int>& s, const std::set<int>& o)
		: ctree_visitor_t(CV_FAST), self_vars(s), obj_vars(o) {}

	int idaapi visit_expr(cexpr_t* e) override {
		if (e->op != cot_asg) return 0;

		loc_t dst, src;
		int sz;
		if (!fold_lvalue(e->x, nullptr, dst, sz) ||
			obj_vars.count(dst.var) == 0 || dst.off != 0 ||
			!fold_addr(e->y, nullptr, src) || self_vars.count(src.var) == 0)
			return 0;

		k = sval_t(src.off);
		found = true;
		return 1;
	}
};

/**
 * @brief Reads `queryInterface`: which IID comparisons lead to storing `this +
 * k` into the out parameter
 */
struct qi_reader_t : public ctree_visitor_t {
	std::set<int> self_vars, iid_vars, obj_vars;
	std::vector<std::pair<const iid_t*, std::array<uchar, 16>>> iids;
	bool numeric = true; /**< Little-endian: match qword/dword constants */
	std::map<qstring, sval_t> found;

	qi_reader_t() : ctree_visitor_t(CV_FAST) {}

	static uint64 le64(const uchar* p) {
		uint64 v = 0;
		for (int i = 7; i >= 0; i--)
			v = (v << 8) | p[i];
		return v;
	}

	bool matches(const cond_consts_t& cc, const uchar (&t)[16]) const {
		if (numeric) {
			if (cc.q.count(le64(t)) != 0 && cc.q.count(le64(t + 8)) != 0)
				return true;
			bool all = true;
			for (int i = 0; i < 4 && all; i++)
				all = cc.d.count(uint32(le64(t + 4 * i))) != 0;
			if (all) return true;
		}
		for (ea_t o : cc.objs) {
			uchar b[16];
			if (get_bytes(b, 16, o) == 16 && memcmp(b, t, 16) == 0) return true;
		}
		return false;
	}

	int idaapi visit_insn(cinsn_t* i) override {
		if (i->op != cit_if || i->cif == nullptr) return 0;

		cond_consts_t cc(iid_vars);
		cc.apply_to(&i->cif->expr, nullptr);
		if (!cc.uses_iid) return 0;

		std::vector<const iid_t*> hit;
		for (const auto& [iid, raw] : iids) {
			uchar t[16];
			memcpy(t, raw.data(), 16);
			if (matches(cc, t)) hit.push_back(iid);
		}
		if (hit.empty()) return 0;

		obj_store_finder_t sf(self_vars, obj_vars);
		sf.apply_to(i->cif->ithen, nullptr);
		if (!sf.found) return 0;

		for (const iid_t* iid : hit)
			found.emplace(iid->name, sf.k);
		return 0;
	}
};

/**
 * @brief Follows copies of the `this`, IID and out-parameter locals
 */
struct copy_finder_t : public ctree_visitor_t {
	std::set<int>* sets[3];
	copy_finder_t(std::set<int>* a, std::set<int>* b, std::set<int>* c)
		: ctree_visitor_t(CV_FAST), sets{ a, b, c } {}

	int idaapi visit_expr(cexpr_t* e) override {
		for (std::set<int>* s : sets)
			absorb_copy(e, *s);
		return 0;
	}
};

/**
 * @brief IID name -> `this` offset, from `queryInterface` in slot 0 of @p vt0
 */
std::map<qstring, sval_t> read_query_interface(ea_t vt0) {
	const ea_t qi = vtbl::slot_func(vt0, 0);
	if (qi == BADADDR) {
		rv_log("    vtable %a: no queryInterface in slot 0", vt0);
		return {};
	}

	cfuncptr_t cf = decompile_at(qi, DECOMP_NO_WAIT | DECOMP_NO_CACHE);
	if (cf == nullptr) return {};
	if (cf->argidx.size() < 3) {
		rv_log("    queryInterface %a: %u arguments, expected 3", qi,
			unsigned(cf->argidx.size()));
		return {};
	}

	qi_reader_t r;
	r.self_vars.insert(cf->argidx[0]);
	r.iid_vars.insert(cf->argidx[1]);
	r.obj_vars.insert(cf->argidx[2]);
	r.numeric = !inf_is_be();

	copy_finder_t cp(&r.self_vars, &r.iid_vars, &r.obj_vars);
	cp.apply_to(&cf->body, nullptr);

	const bool com = inf_get_filetype() == f_PE;
	for (const iid_t& k : KNOWN_IIDS) {
		uchar t[16];
		tuid_from_longs(k.l, com, t);
		std::array<uchar, 16> a;
		memcpy(a.data(), t, 16);
		r.iids.emplace_back(&k, a);
	}

	r.apply_to(&cf->body, nullptr);

	if (r.found.empty())
		rv_log("    queryInterface %a: no IID comparisons read", qi);
	else
		for (const auto& [n, k] : r.found)
			rv_log("    queryInterface %a: %s -> this%+lld", qi, n.c_str(),
				(long long)k);
	return r.found;
}

/** @brief The interface of an `X_vtbl` typed vtable, or empty */
qstring vtbl_iface(ea_t vt) {
	tinfo_t cur;
	qstring n;
	if (!get_tinfo(&cur, vt) || !cur.get_type_name(&n) || !n.ends_with("_vtbl"))
		return qstring();
	n.resize(n.length() - 5);
	return n;
}

/** @brief Whether the vtable at @p vt has a user type or a `_vtbl` type already
 */
bool already_typed(ea_t vt) { return is_userti(vt) || !vtbl_iface(vt).empty(); }

} // namespace

/**
 * @brief Finds the vtables stored by the create function of @p r and pins their
 * interface types
 *
 * The interface comes from RTTI, or without it from the IIDs `queryInterface`
 * compares. Stores are read from the function itself or from the constructor it
 * calls.
 */
void type_object(const class_rec_t& r) {

	// Subobject offset -> vtable, from an inlined or a leaf constructor
	std::map<sval_t, ea_t> vts;
	cfuncptr_t cf = decompile_at(r.create, DECOMP_NO_WAIT | DECOMP_NO_CACHE);
	if (!cf) return;

	vtbl::store_finder_t vf;
	vf.apply_to(&cf->body, nullptr);

	if (!vf.hits.empty()) {
		// The object is the vtable store target that is returned
		int var = vf.hits.front().var_idx;
		loc_t ret;
		if (return_loc(cf, ret))
			for (const auto& h : vf.hits)
				if (h.var_idx == ret.var) {
					var = h.var_idx;
					break;
				}
		vts = vtbl::ctor_vtables(cf, var);
	}

	ctor_candidate_finder_t cfinder;
	cfinder.apply_to(&cf->body, nullptr);

	for (ea_t cand : cfinder.candidates) {
		if (ensure_func(cand) == nullptr) continue;

		cfuncptr_t ccf = decompile_at(cand, DECOMP_NO_WAIT | DECOMP_NO_CACHE);
		if (ccf == nullptr || ccf->argidx.empty()) continue;

		vts = vtbl::ctor_vtables(ccf, ccf->argidx[0]);
		if (!vts.empty()) {
			rv_log("    constructor %a", cand);
			break;
		}
	}

	if (vts.empty()) {
		rv_log("  object of \"%s\": no vtable stores found", r.name.c_str());
		return;
	}

	bool qi_read = false;
	std::map<qstring, sval_t> qi;
	std::map<sval_t, qstring> ifaces; // this offset -> typed interface

	for (const auto& [off, vt] : vts) {
		qstring iface, why;
		rtti::class_info ci;

		if (rtti::parse_rtti(vt, &ci)) {
			iface = rtti_iface(vt, ci, why);

		} else {
			if (!qi_read) {
				auto it0 = vts.find(0);
				if (it0 != vts.end()) qi = read_query_interface(it0->second);
				qi_read = true;
			}

			std::vector<qstring> names;
			for (const auto& [n, k] : qi)
				if (k == off) names.push_back(n);

			iface = largest_fit(names, vt);
			if (iface.empty())
				why = names.empty()
						  ? "no RTTI, queryInterface returns no IID here"
						  : "no RTTI, no declared vtable type fits the IIDs";
		}

		if (iface.empty()) {
			rv_log("  object of \"%s\": vtable %a at +0x%llX left alone: %s",
				r.name.c_str(), vt, (uint64)off, why.c_str());
			continue;
		}
		if (already_typed(vt)) {
			rv_log("  object of \"%s\": vtable %a at +0x%llX already typed",
				r.name.c_str(), vt, (uint64)off);
			const qstring cur = vtbl_iface(vt);
			if (!cur.empty()) ifaces[off] = cur;
			continue;
		}

		vtbl::pin(vt, (iface + "_vtbl").c_str());
		ifaces[off] = iface;
		rv_log("  object of \"%s\": vtable %a at +0x%llX -> %s", r.name.c_str(),
			vt, (uint64)off, iface.c_str());
	}

	type_return(r, ifaces);
}

} // namespace rv::vst3

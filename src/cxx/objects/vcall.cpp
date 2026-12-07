/**
 * @file vcall.cpp
 * @brief Virtual calls read from the ctree, and the locals they go through
 */
#include "vcall.hpp"
#include "detail.hpp"
#include "cxx/vtable/ctree.hpp"

namespace rv::vtbl {

namespace detail {

cexpr_t* defs_t::single(int var, int depth) const {
	auto it = rhs.find(var);
	if (it == rhs.end()) return nullptr;

	const std::vector<cexpr_t*>& v = it->second;
	if (v.size() == 1) return v.front();
	if (depth <= 0) return nullptr;

	for (size_t i = 1; i < v.size(); i++)
		if (!same(v.front(), v[i], depth - 1)) return nullptr;
	return v.front();
}

bool defs_t::same(const cexpr_t* a, const cexpr_t* b, int depth) const {
	a = strip_casts(const_cast<cexpr_t*>(a));
	b = strip_casts(const_cast<cexpr_t*>(b));
	if (a == nullptr || b == nullptr) return false;

	if (a->op == cot_var && b->op == cot_var && a->v.idx == b->v.idx)
		return true;
	if (depth > 0) {
		if (a->op == cot_var)
			if (const cexpr_t* r = single(a->v.idx, depth - 1))
				return same(r, b, depth - 1);
		if (b->op == cot_var)
			if (const cexpr_t* r = single(b->v.idx, depth - 1))
				return same(a, r, depth - 1);
	}
	if (a->op != b->op) return false;

	switch (a->op) {
	case cot_var: return false; // different locals
	case cot_num: return a->numval() == b->numval();
	case cot_obj: return a->obj_ea == b->obj_ea;
	case cot_ptr:
		return a->type.get_size() == b->type.get_size() &&
			   same(a->x, b->x, depth);
	case cot_memptr:
	case cot_memref: return a->m == b->m && same(a->x, b->x, depth);
	case cot_ref:	 return same(a->x, b->x, depth);
	case cot_add:
	case cot_sub:
	case cot_idx:
		return same(a->x, b->x, depth) && same(a->y, b->y, depth) &&
			   (a->op != cot_add && a->op != cot_sub ||
				   scaled_off(a, 1) == scaled_off(b, 1));
	default: return false; // calls and the rest: not followed
	}
}

cexpr_t* follow(cexpr_t* e, const defs_t& d) {
	e = strip_casts(e);

	for (int i = 0; i < 4 && e != nullptr && e->op == cot_var; i++) {
		cexpr_t* r = d.single(e->v.idx);
		if (r == nullptr) break;
		e = strip_casts(r);
	}

	return e;
}

bool split_load(cexpr_t* e, cexpr_t*& base, int64& off) {
	switch (e->op) {

	case cot_ptr: {
		cexpr_t* a = strip_casts(e->x);

		if (a->op == cot_add || a->op == cot_sub) {
			const cexpr_t* y = strip_casts(a->y);
			if (y->op != cot_num) return false; // indexed: not a slot

			int64 k = int64(y->numval());
			if (a->op == cot_sub) k = -k;

			base = a->x;
			off = scaled_off(a, k);
			return true;
		}

		base = a;
		off = 0;
		return true;
	}

	case cot_memptr:
		base = e->x;
		off = e->m;
		return true;

	case cot_idx: {
		const cexpr_t* y = strip_casts(e->y);
		const size_t es = e->type.get_size();
		if (y->op != cot_num || es == BADSIZE) return false;

		base = e->x;
		off = int64(y->numval()) * int64(es);

		return true;
	}

	default: return false;
	}
}

qstring pointee_name(const tinfo_t& t) {
	qstring n;
	if (!t.is_ptr()) return n;

	const tinfo_t p = t.get_pointed_object();
	if (p.is_struct() || p.is_union()) p.get_type_name(&n);
	return n;
}

qstring returned_class(cexpr_t* e) {
	e = strip_casts(e);
	if (e == nullptr || e->op != cot_call) return {};

	const cexpr_t* fn = strip_casts(e->x);
	if (fn->op != cot_memptr && fn->op != cot_memref && fn->op != cot_obj)
		return {};

	tinfo_t t = fn->type;
	if (t.is_funcptr()) t = t.get_pointed_object();
	func_type_data_t ft;
	if (!t.get_func_details(&ft)) return {};
	return pointee_name(ft.rettype);
}

bool is_this_plus(const cfunc_t* cf, cexpr_t* e, const defs_t& d, sval_t& k) {
	if (cf->argidx.empty() || e == nullptr) return false;
	e = follow(e, d);
	k = 0;

	if (e->op == cot_add || e->op == cot_sub) {
		const cexpr_t* y = strip_casts(e->y);
		if (y->op != cot_num) return false;
		int64 n = int64(y->numval());
		if (e->op == cot_sub) n = -n;
		k = sval_t(scaled_off(e, n));
		e = follow(e->x, d);
	}
	return e->op == cot_var && e->v.idx == cf->argidx[0];
}

} // namespace detail

using namespace detail;

bool read_vcall(cfunc_t* cf, cexpr_t* call, vcall_t& out) {
	if (call == nullptr || call->op != cot_call) return false;

	defs_t d;
	d.apply_to(&cf->body, nullptr);

	// the slot: *(vptr + k)
	cexpr_t* slot = follow(call->x, d);
	cexpr_t* vptr;
	if (!split_load(slot, vptr, out.slot_off)) return false;

	// typed: obj->__vftable->method, the vtable type names the class
	qstring vt_name = pointee_name(vptr->type);
	if (vt_name.ends_with("_vtbl")) {
		vt_name.resize(vt_name.length() - 5);
		out.declared = vt_name;
	}

	// the vptr: *(obj + sub)
	vptr = follow(vptr, d);
	cexpr_t* obj;
	if (!split_load(vptr, obj, out.sub)) return false;

	// through the local it was put in: v5 = data->outputParameterChanges
	out.obj = follow(obj, d);
	if (!typed_field(out.obj, out.field_of, out.field_off))
		out.field_of.clear();
	if (out.declared.empty()) {
		out.declared = pointee_name(obj->type);
		if (out.declared.empty())
			out.declared = pointee_name(strip_casts(obj)->type);
		if (out.declared.empty()) out.declared = pointee_name(out.obj->type);
		if (out.declared.empty()) out.declared = returned_class(out.obj);
	}

	return true;
}

} // namespace rv::vtbl

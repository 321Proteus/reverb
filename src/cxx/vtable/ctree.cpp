/**
 * @file ctree.cpp
 * @brief Vtables in decompiled code: references, vptr stores and slots.
 */
#include "ctree.hpp"
#include "db/read.hpp"
#include "decomp/ctree.hpp"

namespace rv::vtbl {

bool unique_slot(ea_t vt, ea_t fn) {
	int uses = 0;
	for (size_t i = 0, n = extent(vt); i < n; i++)
		if (slot_func(vt, int(i)) == fn && ++uses > 1) return false;
	return uses == 1;
}

ea_t ref(cexpr_t* e) {
	e = strip_casts(e);
	int64 off = 0;
	if (e->op == cot_add || e->op == cot_sub) {
		cexpr_t* n = strip_casts(e->y);
		if (n->op != cot_num) return BADADDR;
		off = scaled_off(e, int64(n->numval()));
		if (e->op == cot_sub) off = -off;
		e = strip_casts(e->x);
	}
	if (e->op == cot_ref) e = strip_casts(e->x);
	if (e->op != cot_obj) return BADADDR;

	const ea_t vt = e->obj_ea + off;
	return looks_like(vt) ? vt : BADADDR;
}

bool typed_field(cexpr_t* e, qstring& st, int64& off) {
	e = strip_casts(e);
	st.clear();

	tinfo_t t;
	if (e->op == cot_memptr) {
		if (!e->x->type.is_ptr()) return false;
		t = e->x->type.get_pointed_object();
	} else if (e->op == cot_memref) {
		t = e->x->type;
	} else
		return false;

	if (!t.is_struct() && !t.is_union()) return false;
	t.get_type_name(&st);
	off = e->m;
	return !st.empty();
}

std::map<sval_t, ea_t> ctor_vtables(cfunc_t* cf, int var) {
	std::map<sval_t, ea_t> out;
	if (cf == nullptr || var < 0) return out;

	store_finder_t vf;
	vf.apply_to(&cf->body, nullptr);

	for (const auto& h : vf.hits)
		if (h.var_idx == var) out[h.this_offset] = h.vtable_ea;
	return out;
}

ea_t ctor_vtable(cfunc_t* cf, int this_var) {
	const auto v = ctor_vtables(cf, this_var);
	auto it = v.find(0);
	return it == v.end() ? BADADDR : it->second;
}

} // namespace rv::vtbl

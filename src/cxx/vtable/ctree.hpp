#pragma once

#include "db/segments.hpp"
#include "decomp/ctree.hpp"
#include "decomp/analysis.hpp"
#include "decomp/stores.hpp"
#include "cxx/vtable/layout.hpp"
#include <hexrays.hpp>
#include <map>
#include <vector>

/**
 * @file ctree.hpp
 * @brief Vtables in decompiled code: references, vptr stores and slots.
 */
namespace rv::vtbl {

/**
 * @brief Vtable address point referenced by expression @p e, or BADADDR
 *
 * Recognized forms:
 * - ``&Plugin::`vftable'`` (MSVC)
 * - `&off_1234` (stripped, address point already labeled)
 * - ``(char *)&`vtable for'X + 16`` (Itanium: offset-to-top and RTTI come
 * first)
 */
ea_t ref(cexpr_t* e);

/**
 * @brief The struct and offset of the typed field @p e reads or writes:
 * `p->m` or `s.m`
 */
bool typed_field(cexpr_t* e, qstring& st, int64& off);

/**
 * @brief Finds stores of a vtable into an object: `*(this + off) = vtable`
 *
 * Locals that hold the object, or a pointer into it, fold back to it: copies,
 * `this + k`, and the value of a direct call that takes the object first. The
 * last one covers constructors that return `this` (Apple arm64, MSVC):
 * `v2 = Base::Base(this); *(_QWORD *)v2 = &vtbl;`
 */
struct store_finder_t : public ctree_visitor_t {
	struct hit_t {
		sval_t this_offset;
		ea_t vtable_ea;
		int var_idx;
		ea_t ctor_ea = BADADDR; // set by callers that search constructors
	};

	std::vector<hit_t> hits; /**< In source visit order */
	alias_map_t alias;		 /**< Local -> the object it points to */

	store_finder_t() : ctree_visitor_t(CV_FAST) {}

	/**
	 * @brief Updates #alias for the assignment of @p y to local @p var
	 */
	void track(int var, cexpr_t* y) {
		y = strip_casts(y);
		loc_t l;
		bool ok = false;

		if (y->op == cot_call) {
			cexpr_t* fn = strip_casts(y->x);

			const bool direct =
				fn->op == cot_obj && y->a != nullptr && !y->a->empty();

			// Ctor(this, ...), with this a local pointing to the object
			const bool first_is_local =
				direct && strip_casts(&y->a->at(0))->op == cot_var;
			const bool first_folds =
				first_is_local && fold_addr(&y->a->at(0), &alias, l);

			ok = first_folds;

		} else if (y->op == cot_var || y->op == cot_add || y->op == cot_sub)
			ok = fold_addr(y, &alias, l);

		if (ok && l.var != var) alias[var] = l;
		else
			alias.erase(var);
	}

	int idaapi visit_expr(cexpr_t* e) override {
		if (e->op != cot_asg) return 0;

		cexpr_t* lhs = strip_casts(e->x);
		if (lhs->op == cot_var) {
			track(lhs->v.idx, e->y);
			return 0;
		}

		const ea_t vt = ref(e->y);
		if (vt == BADADDR) return 0;

		loc_t l;
		int sz;
		if (!fold_lvalue(e->x, &alias, l, sz)) return 0;

		hits.push_back({ sval_t(l.off), vt, l.var });
		return 0;
	}
};

/**
 * @brief Vptr stores into local @p var by subobject offset
 *
 * The last store per offset wins. Only valid for constructors: base
 * constructors store first and the class overwrites. Destructors store in the
 * opposite order.
 */
std::map<sval_t, ea_t> ctor_vtables(cfunc_t* cf, int var);

/**
 * @brief The vtable stored last at `this+0`, i.e. the class the function
 * constructs
 */
ea_t ctor_vtable(cfunc_t* cf, int this_var);

/**
 * @brief Function in slot @p slot of @p vt, through thunks, or BADADDR
 */
inline ea_t slot_func(ea_t vt, int slot) {
	if (vt == BADADDR || slot < 0) return BADADDR;
	const ea_t t = read_slot(vt, size_t(slot));
	return is_code_addr(t) ? resolve_thunk(t) : BADADDR;
}

/**
 * @brief Whether @p fn fills a single slot of @p vt
 *
 * A stub that the linker merged for several methods (an empty one, return 0)
 * fills more, and implements none of them in particular.
 */
bool unique_slot(ea_t vt, ea_t fn);

} // namespace rv::vtbl

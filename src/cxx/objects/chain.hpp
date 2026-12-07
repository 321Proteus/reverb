#pragma once

#include "cxx/vtable/ctree.hpp"
#include "decomp/ctree.hpp"
#include "decomp/analysis.hpp"
#include <hexrays.hpp>
#include <map>
#include <set>
#include <vector>

/**
 * @file chain.hpp
 * @brief Objects through functions: constructor candidates and chains, and
 * virtual calls on a tracked object.
 */
namespace rv {

/**
 * @brief Finds direct calls whose first argument is a local or `&local`
 * (potential constructors)
 */
struct ctor_candidate_finder_t : public ctree_visitor_t {
	std::vector<ea_t> candidates; /**< Callee addresses */

	ctor_candidate_finder_t() : ctree_visitor_t(CV_FAST) {}

	int idaapi visit_expr(cexpr_t* e) override {
		if (e->op != cot_call) return 0;

		cexpr_t* callee = strip_casts(e->x);
		if (callee->op != cot_obj) return 0;

		carglist_t* args = e->a;
		if (!args || args->empty()) return 0;

		cexpr_t* a0 = strip_casts(&args->at(0));
		if (a0->op == cot_ref) a0 = strip_casts(a0->x);
		if (a0->op != cot_var) return 0;

		candidates.push_back(callee->obj_ea);
		return 0;
	}
};

/**
 * @brief Tracks one object through a function and finds virtual calls on it
 *
 * Follows the locals that hold the object (objvars), its vtable (vtvars) and
 * methods loaded from it (fnvars).
 * Pointers reached through the fields (parts) are other objects, e.g. a
 * wrapper's plugin member: calls on them are followed but the vtable doesn't
 * matter. With vptrs filled, fields at those offsets are secondary vptrs of
 * the same object, and calls through them use that vtable.
 */
struct obj_tracker_t {

	std::set<int> objvars;
	std::set<int> vtvars;
	std::map<int, int> fnvars; // locals holding vtable loaded methods
	std::set<int> parts;
	int src_var = -1; // object = *(src_var + src_off), e.g. effect->object
	int64 src_off = -1;

	ea_t vtable = BADADDR;
	std::map<sval_t, ea_t> vptrs; // optional: subobject offset -> vtable

	/** vptr offsets of vtvars/fnvars, absent = 0 (primary) */
	std::map<int, sval_t> var_vptr;

	bool is_object(cexpr_t* e) const {
		e = strip_casts(e);
		if (e == nullptr) return false;

		if (e->op == cot_var) return objvars.count(e->v.idx) != 0;

		return src_var >= 0 && is_load_of(e, src_var, src_off);
	}

	/**
	 * @brief Whether @p e is `*obj`, `obj->vfptr`, a secondary vptr from vptrs
	 * or a local holding one; @p off receives its subobject offset
	 */
	bool vptr_of(cexpr_t* e, sval_t& off) const;

	bool is_vtable(cexpr_t* e) const {
		sval_t off;
		return vptr_of(e, off);
	}

	/**
	 * @brief Whether @p e is a pointer reached through the object:
	 * `obj->field`, `*(obj + k)`, `&obj->m`, `obj + k`, recursively
	 *
	 * Never the object or its vptrs (`*obj`).
	 */
	bool is_part(cexpr_t* e) const;

	/**
	 * @brief Updates the tracked locals from an assignment: `vX = obj` / `*obj`
	 * /
	 * `(*obj)[n]` / `obj->field`. Call for every assignment
	 */
	void absorb(cexpr_t* asg);

	/**
	 * @brief Slot called by a virtual call, if @p callee is one
	 *
	 * Forms:
	 *
	 * - `(*(fn **)(*(_QWORD *)obj + 8))(obj, ...)`: byte offset
	 * - `(*((fn **)*obj + 1))(obj, ...)`: scaled pointer arithmetic
	 * - `v7 = *obj; v7[1](obj, ...)`: index into a vtable local
	 * - `v8 = *(*obj + 8); v8(obj, ...)`: method local
	 * - `obj->vfptr->member(...)`: typed vtable
	 *
	 * The vtable itself must come from the object, which rejects plain function
	 * pointer fields such as `obj->callback()`. @p vptr_off receives the
	 * subobject offset of the vptr used (0 = primary).
	 */
	bool vcall_slot(
		cexpr_t* callee, int& slot, sval_t* vptr_off = nullptr) const;

	/**
	 * @brief Vtable of the subobject at @p off
	 */
	ea_t vtable_at(sval_t off) const {
		auto it = vptrs.find(off);
		if (it != vptrs.end()) return it->second;
		return off == 0 ? vtable : BADADDR;
	}

	/**
	 * @brief Virtual call target, BADADDR if not virtual
	 */
	ea_t vcall_target(cexpr_t* callee) const {
		int slot;
		sval_t off;
		return vcall_slot(callee, slot, &off)
				   ? vtbl::slot_func(vtable_at(off), slot)
				   : BADADDR;
	}
};

/**
 * @brief The method that a function only forwards to virtually, on the object
 * it reaches through an argument, e.g. a VST2 callback:
 * `(*(*effect->object + 344))(effect->object, ...)`
 *
 * obj.src_off and obj.vtable describe the object, src_var is filled.
 */
ea_t virtual_tail_callee(ea_t fn, obj_tracker_t obj);

} // namespace rv

namespace rv::vtbl {

/**
 * @brief A constructor at the end of a chain: the most derived class
 */
struct ctor_leaf_t {
	ea_t ctor = BADADDR;   /**< The constructor */
	ea_t vtable = BADADDR; /**< The vtable it stores at this+0 */
	int hops = 0;		   /**< Constructors between it and the start, +1 */
};

/**
 * @brief Collects the classes constructed on top of @p ctor_ea into @p out
 *
 * Callers that pass their own this to @p ctor_ea and then store a vtable of
 * their own are derived constructors. The ends of these chains are the most
 * derived classes; there are several in shell plugins.
 *
 * @param ctors Receives the leaf constructors too, if not null
 * @param hops  Distance of @p ctor_ea from the start of the walk
 */
void ctor_chain_leaves(ea_t ctor_ea, int depth, std::set<ea_t>& seen,
	std::vector<ea_t>& out, std::vector<ctor_leaf_t>* ctors = nullptr,
	int hops = 0);

/**
 * @brief Constructors at the ends of the chains above @p ctor_ea
 */
inline std::vector<ea_t> most_derived(ea_t ctor_ea, int depth = 4) {
	std::vector<ea_t> out;
	std::set<ea_t> seen;
	ctor_chain_leaves(ctor_ea, depth, seen, out);
	return out;
}

/**
 * @brief The most derived constructors built on top of @p ctor_ea, which is
 * its own leaf when nothing derives from it
 */
inline std::vector<ctor_leaf_t> most_derived_ctors(
	ea_t ctor_ea, int depth = 4) {
	std::vector<ea_t> vts;
	std::vector<ctor_leaf_t> out;
	std::set<ea_t> seen;
	ctor_chain_leaves(ctor_ea, depth, seen, vts, &out);
	return out;
}

} // namespace rv::vtbl

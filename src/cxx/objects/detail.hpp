#pragma once

/**
 * @file detail.hpp
 * @brief Internal to the cxx/objects sources: reading pointers and vtable
 * loads through the locals of a function.
 */
#include "decomp/ctree.hpp"
#include <hexrays.hpp>
#include <map>
#include <vector>

namespace rv::vtbl::detail {

/**
 * @brief The right sides of the locals, for those assigned once or always
 * the same value: `v100 = *(__int64 **)a1` on two paths
 */
struct defs_t : public ctree_visitor_t {
	std::map<int, std::vector<cexpr_t*>> rhs;

	defs_t() : ctree_visitor_t(CV_FAST) {}

	int idaapi visit_expr(cexpr_t* e) override {
		if (e->op != cot_asg) return 0;

		const cexpr_t* l = strip_casts(e->x);
		if (l->op == cot_var) rhs[l->v.idx].push_back(e->y);
		return 0;
	}

	/** Locals followed when comparing right sides */
	static constexpr int SAME_DEPTH = 3;

	/**
	 * The right side of @p var if it is assigned once, or always the same
	 * value (compared @p depth locals deep); else null
	 */
	cexpr_t* single(int var, int depth = SAME_DEPTH) const;

	/**
	 * Whether a and b compute the same value: casts aside, locals replaced
	 * by their single right side. `*v100` is `**(_QWORD **)a1` with
	 * `v100 = *(__int64 **)a1`
	 */
	bool same(const cexpr_t* a, const cexpr_t* b, int depth) const;
};

/** @brief @p e, through the locals assigned once */
cexpr_t* follow(cexpr_t* e, const defs_t& d);

/**
 * @brief Splits a load into the pointer it reads through and a constant byte
 * offset: `*(p + k)`, `p->m`, `p[k]`
 */
bool split_load(cexpr_t* e, cexpr_t*& base, int64& off);

/** @brief The name of the struct @p t points to, or empty */
qstring pointee_name(const tinfo_t& t);

/**
 * @brief The class a call returns by its callee's declared prototype:
 * `v102 = changes->addParameterData(...)` returns `IParamValueQueue *` even
 * when Hex-Rays casts the call to return `__int64`
 */
qstring returned_class(cexpr_t* e);

/**
 * @brief Whether @p e is `this` of @p cf plus a constant, through locals
 * assigned once; @p k receives the constant
 */
bool is_this_plus(const cfunc_t* cf, cexpr_t* e, const defs_t& d, sval_t& k);

/** @brief Collects the assignments of a function */
struct asg_collector_t : public ctree_visitor_t {
	std::vector<cexpr_t*> asgs;
	asg_collector_t() : ctree_visitor_t(CV_FAST) {}
	int idaapi visit_expr(cexpr_t* e) override {
		if (e->op == cot_asg) asgs.push_back(e);
		return 0;
	}
};

/** @brief Constructor calls followed for one member at most */
constexpr int MAX_DEPTH = 4;

/** @brief Calls a struct's builder passes it to, followed for its members */
constexpr int MAX_STRUCT_CALLS = 2;

} // namespace rv::vtbl::detail

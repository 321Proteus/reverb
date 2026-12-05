#pragma once

/**
 * @file walker.hpp
 * @brief Audio taint inside one decompiled function.
 */
#include "value.hpp"
#include "decomp/stores.hpp"
#include <hexrays.hpp>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace rv::taint {

/** @brief What a function does with the audio, bits of func_taint_t::roles */
enum role_t : uint32 {
	R_READ = 1,	 /**< Loads samples */
	R_WRITE = 2, /**< Stores samples into a tainted buffer */
	R_PASS = 4,	 /**< Hands tainted pointers to other functions */
	R_STASH = 8, /**< Stores taint into memory it got through an argument */
	R_COPY = 16, /**< Copies a buffer (memcpy-like) */
};

/** @brief Short display text of role bits, e.g. `read,write` */
qstring roles_str(uint32 roles);

/**
 * @brief Memory written with taint: (root local or FRAME_ROOT, byte offset)
 */
typedef std::pair<int, int64> region_key_t;

/**
 * @brief The audio taint of one function
 *
 * Flow-insensitive: a local is tainted if any assignment to it is.
 */
struct func_taint_t {
	std::map<int, taint_val_t> vars; /**< lvar index -> value it holds */
	std::map<region_key_t, taint_val_t>
		regions;				/**< Untainted memory written with taint */
	taint_val_t ret;			/**< Taint of the returned values */
	uint32 roles = 0;			/**< role_t bits */
	ea_t first_read = BADADDR;	/**< First sample load seen */
	ea_t first_write = BADADDR; /**< First sample store seen */
};

class taint_walker_t;

/**
 * @brief Resolves the calls a walker meets: what the callee returns and
 * writes through its arguments
 */
struct call_hook_t {
	virtual ~call_hook_t() = default;

	/**
	 * @brief Called for every non-helper call, on every pass
	 *
	 * Must be idempotent: the walker calls it again until nothing changes.
	 *
	 * @param w    The walker of the calling function
	 * @param call The call expression
	 * @return Taint of the call's result
	 */
	virtual taint_val_t on_call(taint_walker_t& w, cexpr_t* call) = 0;
};

/**
 * @brief Where an argument points: a region root and the offset it starts at
 */
struct pointee_t {
	region_key_t base;		 /**< Root and offset of the first byte */
	int64 bound = INT64_MAX; /**< Bytes the object spans, from base */
};

/**
 * @brief Propagates taint through the ctree of one function until nothing
 * changes
 *
 * Seed #state.vars with the tainted arguments, then call run(). Data flow
 * only: comparisons and control dependence do not taint.
 */
class taint_walker_t : public ctree_visitor_t {
public:
	cfunc_t* cf;		/**< Function walked */
	func_taint_t state; /**< Taint found, seeded with the arguments */

	/**
	 * @param f    Decompiled function
	 * @param dirs Direction overrides of the active formats
	 * @param hook Resolver of non-helper calls, null to ignore them
	 */
	taint_walker_t(cfunc_t* f, const std::vector<const dir_spec_t*>& dirs,
		call_hook_t* hook = nullptr);

	/**
	 * @brief Walks the body until the taint stops growing
	 *
	 * @param max_iter Upper bound on the passes
	 * @return The number of passes made
	 */
	int run(int max_iter = 16);

	/**
	 * @brief The taint of the value @p e evaluates to, empty if none
	 *
	 * Records the sample loads it sees as R_READ.
	 */
	taint_val_t eval(cexpr_t* e);

	/**
	 * @brief The class @p e points to, by its shape: a tainted pointer to a
	 * struct, or a member loaded through one even if it carries no audio
	 * (`data->outputParameterChanges`)
	 *
	 * @return The type name, or empty
	 */
	qstring class_of(cexpr_t* e);

	/** @brief ctree_visitor_t callback: assignments, loads and stores */
	int idaapi visit_expr(cexpr_t* e) override;

	/** @brief ctree_visitor_t callback: returned values */
	int idaapi visit_insn(cinsn_t* i) override;

	/**
	 * @brief The memory the pointer argument @p e points to, as a region
	 *
	 * `p` and `p + k` point into the regions of `p`, `&local` and `&local.m`
	 * into the frame (or into the local itself if it is no stack object).
	 * `p + k` ends where the next `p + k'` passed to a call starts.
	 */
	bool pointee(cexpr_t* e, pointee_t& out) const;

	/**
	 * @brief The tainted memory of @p p by offset from its base: regions, and
	 * tainted stack locals inside a split frame struct
	 */
	std::map<int64, taint_val_t> pointee_taint(const pointee_t& p) const;

	/**
	 * @brief Taints the memory at @p off from the base of @p p, as written by
	 * a callee
	 */
	void taint_pointee(const pointee_t& p, int64 off, const taint_val_t& v);

	/**
	 * @brief Models a memory copy from @p src to @p dst (memcpy and the like)
	 *
	 * A copied buffer taints the destination like the source; a copied
	 * struct moves the taint of its members.
	 */
	void copy(cexpr_t* dst, cexpr_t* src, ea_t ea);

	/** @brief Taints the local @p var with @p v */
	void taint_var(int var, const taint_val_t& v) { merge(state.vars[var], v); }

	/** @brief Records a role bit */
	void add_role(uint32 role) { state.roles |= role; }

	/** @brief Direction overrides of the active formats */
	const std::vector<const dir_spec_t*>& dirs() const { return dirs_; }

private:
	const std::vector<const dir_spec_t*>& dirs_;
	call_hook_t* hook_;
	bool changed_ = false;
	std::map<int64, int> stk_vars_; /**< Frame offset -> stack local */

	/** Pointer local -> the (local, offset) it is always set to, built on
	 * first use: `v15 = a1 + 932` */
	mutable std::map<int, loc_t> derived_;
	mutable bool derived_built_ = false;

	/**
	 * @brief @p l moved from a derived pointer to the local it points into:
	 * `*v15` with `v15 = a1 + 932` is `*(a1 + 3728)`. An incremented one
	 * (`++v15`) keeps its starting offset, inside the same buffer
	 */
	void underive(loc_t& l) const;

	/** Local -> the offsets `local + k` (k > 0) passed to calls, built on
	 * first use: where the member objects of an object lie */
	mutable std::map<int, std::set<int64>> call_offs_;
	mutable bool call_offs_built_ = false;

	/**
	 * @brief Bytes from `var + off` to the next larger `var + k` passed to a
	 * call, INT64_MAX if none: `revbase(a1 + 232)` next to
	 * `progenitor(a1 + 832)` ends at +832
	 */
	int64 sibling_bound(int var, int64 off) const;

	/**
	 * @brief The tainted pointer an lvalue is accessed through, its offset
	 * moved to the accessed member
	 *
	 * @param e    `*p`, `p->m`, `p[i]` or `x.m` over one of them
	 * @param ptr Receives the pointer taint, empty if the base is untainted
	 * @return false if @p e is no such lvalue
	 */
	bool lvalue_ptr(cexpr_t* e, taint_val_t& ptr);

	/**
	 * @brief The region key of an lvalue in untainted memory, in frame terms
	 * for stack objects
	 */
	bool region_of(cexpr_t* e, region_key_t& out) const;

	/**
	 * @brief The key of "some element" of the local array @p e indexes by a
	 * variable (`src[i]`, `*(_OWORD *)&src[i]`): (lvar, OFF_ANY)
	 *
	 * Only variable-index accesses share it; `src[0]` keeps its own slot, as
	 * local arrays are often scratch reused for unrelated data. Passing the
	 * array to a call does not carry it.
	 */
	bool array_slot(cexpr_t* e, region_key_t& out) const;

	/** @brief The taint of a load expression (`*p`, `p->m`, `p[i]`, `x.m`) */
	taint_val_t eval_load(cexpr_t* e);

	/** @brief The taint of a helper (intrinsic) call */
	taint_val_t eval_helper(cexpr_t* call);

	/** @brief Taints the lvalue @p lhs with @p v */
	void store(cexpr_t* lhs, const taint_val_t& v, ea_t ea);

	/** @brief Records a sample load or store at @p ea */
	void mark(uint32 role, ea_t ea);

	/** @brief Merges @p v into @p dst, noting a change */
	void merge(taint_val_t& dst, const taint_val_t& v) {
		if (dst.merge(v)) changed_ = true;
	}
};

} // namespace rv::taint

#pragma once

/**
 * @file engine.hpp
 * @brief Interprocedural audio tainting with a worklist over functions, one
 * merged context each, with summaries of what they return and write through
 * their arguments
 */
#include "walker.hpp"
#include "cxx/objects/devirt.hpp"
#include <deque>
#include <map>
#include <set>
#include <utility>
#include <vector>

namespace rv::taint {

/** @brief (argument position, byte offset into its pointee) */
typedef std::pair<int, int64> arg_mem_t;

/**
 * @brief The taint a function is entered with, joined over all call sites
 */
struct entry_t {
	std::map<int, taint_val_t> args;	  /**< Argument values */
	std::map<arg_mem_t, taint_val_t> mem; /**< Memory the arguments point to */

	/** @brief Joins @p o into this entry; true if it grew */
	bool merge(const entry_t& o);

	/** @brief Number of arguments the callee must have to receive it all */
	int min_args() const;
};

/**
 * @brief What a function hands back to its callers
 */
struct summary_t {
	taint_val_t ret;					  /**< Returned value */
	std::map<arg_mem_t, taint_val_t> mem; /**< Written through arguments */

	/** @brief Joins @p o into this summary; true if it grew */
	bool merge(const summary_t& o);
};

/**
 * @brief Everything known about one tainted function
 */
struct func_rec_t {
	entry_t entry;				 /**< Taint it is entered with */
	summary_t sum;				 /**< Taint it hands back */
	func_taint_t state;			 /**< Result of its last walk */
	std::set<ea_t> callers;		 /**< Tainted functions calling it */
	ea_t first_caller = BADADDR; /**< Caller it was reached from first */
	tinfo_t site;				 /**< Callee type at the first call site */
	vtbl::class_set_t self; /**< What its `this` may be, from its callers */
	int depth = 0;			/**< Calls from the nearest seed */
	int runs = 0;			/**< Walks made */
	qstring why;			/**< What queued the last walk */
	bool queued = false;	/**< In the worklist */
	bool walked = false;	/**< Decompiled and walked at least once */
};

/**
 * @brief A call with audio arguments that is not a plain direct call
 */
struct call_note_t {
	enum kind_t {
		VIRTUAL,  /**< Resolved through RTTI and followed */
		INDIRECT, /**< Not followed */
		LIBRARY,  /**< Into library code without a model */
	} kind = INDIRECT;
	ea_t site = BADADDR;	   /**< The call */
	ea_t func = BADADDR;	   /**< The function making it */
	std::vector<ea_t> targets; /**< VIRTUAL: the functions followed */
	qstring what; /**< How it was resolved, why not, or the library name */
	qstring args; /**< Tainted arguments: `1 *2`, arg 1 and what 2 points to */
};

/**
 * @brief Limits of a propagation, hits are logged
 */
struct engine_limits_t {
	size_t max_funcs = 4000; /**< Functions tracked */
	int max_depth = 24;		 /**< Calls followed from a seed */
	int max_runs = 32;		 /**< Walks of one function */
	size_t max_vtargets = 4; /**< Targets of one virtual call followed */
};

/**
 * @brief Propagates audio taint from the seeds through direct calls until
 * every entry and summary is stable
 *
 * Context-insensitive: a callee sees the join of all its tainted call sites,
 * and a call site only gets the summary back when it passes taint itself.
 */
class engine_t : public call_hook_t {
public:
	/**
	 * @param dirs   Direction overrides of the active formats
	 * @param devirt Resolves virtual calls, may be null
	 * @param lim    Limits of the propagation
	 */
	engine_t(const std::vector<const dir_spec_t*>& dirs,
		const vtbl::devirt_t* devirt = nullptr, engine_limits_t lim = {})
		: dirs_(dirs), devirt_(devirt), lim_(lim) {}

	/**
	 * @brief Enters @p ea with argument @p arg tainted as @p v
	 */
	void add_seed(ea_t ea, int arg, const taint_val_t& v);

	/** @brief Runs the worklist until nothing changes */
	void run();

	/** @brief Every function reached, by address */
	const std::map<ea_t, func_rec_t>& funcs() const { return funcs_; }

	/** @brief Number of limit hits: depth, function count and walks */
	int cap_hits() const { return cap_hits_; }

	/** @brief The calls that are not plain direct calls, in walk order */
	const std::vector<call_note_t>& notes() const { return notes_; }

	/** @brief Code xrefs added from resolved virtual calls to their targets */
	int xrefs() const { return xrefs_; }

	/** @brief Bits of a call edge */
	enum : uchar { E_DIRECT = 1, E_VIRTUAL = 2 };

	/** @brief (caller, callee) -> E_DIRECT / E_VIRTUAL of the tainted calls */
	const std::map<std::pair<ea_t, ea_t>, uchar>& edges() const {
		return edges_;
	}

	/** @brief call_hook_t: resolves a call and feeds its callee */
	taint_val_t on_call(taint_walker_t& w, cexpr_t* call) override;

private:
	const std::vector<const dir_spec_t*>& dirs_;
	const vtbl::devirt_t* devirt_;
	engine_limits_t lim_;
	std::map<ea_t, func_rec_t> funcs_;
	std::deque<ea_t> queue_;
	ea_t cur_ = BADADDR;	/**< Function being walked */
	std::set<ea_t> logged_; /**< Call sites and imports already logged */
	int cap_hits_ = 0;
	std::vector<call_note_t> notes_;
	int xrefs_ = 0;
	std::map<std::pair<ea_t, ea_t>, uchar> edges_;

	/** @brief Queues @p ea unless it is queued already */
	void enqueue(ea_t ea);

	/** @brief Decompiles and walks @p ea with its current entry */
	void analyze(ea_t ea);

	/** @brief Whether @p key (a call site or function) is logged the first time
	 */
	bool once(ea_t key);

	/**
	 * @brief What one call site hands its callee: argument values and the
	 * memory they point to
	 */
	struct site_t {
		entry_t e;
		std::vector<taint_val_t> vals;
		std::vector<pointee_t> ptees;
		std::vector<bool> has_ptee;
		bool any = false; /**< Anything tainted */
	};

	/**
	 * @brief Feeds the call @p call of @p target, a direct call or a resolved
	 * virtual one, and returns what it hands back
	 *
	 * @param this_delta Added to `this` (argument 0) by an adjustor thunk
	 * @param virt       A resolved virtual call
	 * @param self       What the callee's `this` is
	 */
	taint_val_t follow(taint_walker_t& w, cexpr_t* call, ea_t target,
		const site_t& site, sval_t this_delta = 0, bool virt = false,
		const vtbl::class_set_t& self = {});

	/**
	 * @brief What the first argument of @p call is, when it is the caller's
	 * `this` plus a constant
	 */
	vtbl::class_set_t passed_self(taint_walker_t& w, cexpr_t* call);

	/**
	 * @brief A call into library code, by its model
	 *
	 * @param w    Walker of the caller
	 * @param call The call
	 * @param name Callee name
	 * @param vals Taint of each argument
	 * @param any  Whether any argument (or its pointee) is tainted
	 */
	taint_val_t library_call(taint_walker_t& w, cexpr_t* call,
		const qstring& name, const std::vector<taint_val_t>& vals, bool any);
};

} // namespace rv::taint

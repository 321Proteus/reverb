#pragma once

/**
 * @file devirt.hpp
 * @brief The functions a virtual call can reach, from RTTI and the vtables.
 *
 * A virtual call `(*(*(obj + sub) + 8 * k))(obj, ...)` reaches slot `k` of
 * the vtable of the dynamic class of `obj`, at the subobject `sub` points
 * into. The dynamic class comes from either `this` (a function held in slot `j`
 * of class C's vtable is a method of C, and of every subclass that inherits it,
 * as each has it in its own vtable) or (the declared type of `obj` (or of its
 * `X_vtbl`): X and every class with X as a non-virtual base)
 */
#include "cxx/rtti/hierarchy.hpp"
#include <hexrays.hpp>
#include <map>
#include <vector>

namespace rv::vtbl {

/**
 * @brief A virtual call as read from the ctree
 */
struct vcall_t {
	cexpr_t* obj = nullptr; /**< Object whose vptr is loaded, through locals
							   assigned once */
	int64 sub = 0;			/**< Offset of the vptr in the object */
	int64 slot_off = 0;		/**< Byte offset of the slot in the vtable */
	qstring declared;		/**< Declared class of the object, or empty */
};

/**
 * @brief Reads @p call as a load of a function pointer from a vptr
 *
 * Function pointers and vptrs held in a local assigned once are followed to
 * their assignment.
 *
 * @return false if the callee is not read from a vtable
 */
bool read_vcall(cfunc_t* cf, cexpr_t* call, vcall_t& out);

/**
 * @brief One function a virtual call may reach
 */
struct vtarget_t {
	ea_t func = BADADDR;   /**< The function, after an adjustor thunk */
	sval_t this_delta = 0; /**< Added to `this` by the thunk in the slot */
};

/**
 * @brief Index of every RTTI vtable and the slots that hold each function
 */
class devirt_t {
public:
	/**
	 * @brief Indexes the vtables of @p classes, which must outlive this
	 */
	void build(const rtti::class_hierarchy& classes);

	/**
	 * @brief The functions the virtual call @p call in @p cf may reach
	 *
	 * @param how  Receives how they were found (`this of C`, `declared X`) or
	 *             why none were
	 * @param hint Class of the object known otherwise (the shape of its
	 *             taint), used when its declared type says nothing
	 * @return Distinct targets; empty if the call is not resolved
	 */
	std::vector<vtarget_t> resolve(cfunc_t* cf, cexpr_t* call,
		qstring* how = nullptr, const char* hint = nullptr) const;

	/** @brief Number of vtables indexed */
	size_t size() const { return sub_of_.size(); }

private:
	const rtti::class_hierarchy* h_ = nullptr;
	std::map<ea_t, sval_t> sub_of_; /**< Vtable -> its subobject offset */
	std::map<ea_t, size_t> extent_; /**< Vtable -> number of slots */
	/** Function -> (vtable, slot) holding it directly */
	std::multimap<ea_t, std::pair<ea_t, size_t>> slots_of_;

	/** @brief The vtable of class @p ti for its subobject at @p sub */
	ea_t vtable_at(ea_t ti, sval_t sub) const;

	/** @brief Adds slot @p idx of @p vt to @p out, unless empty or pure */
	void add_slot(ea_t vt, size_t idx, std::vector<vtarget_t>& out) const;

	/** @brief Candidates from `this` being the current function's object */
	bool from_this(ea_t func, const vcall_t& vc, size_t idx,
		std::vector<vtarget_t>& out, qstring* how) const;

	/** @brief Candidates from the declared class of the object */
	bool from_declared(const vcall_t& vc, size_t idx,
		std::vector<vtarget_t>& out, qstring* how) const;
};

} // namespace rv::vtbl

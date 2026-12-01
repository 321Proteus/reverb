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
#include "ctors.hpp"
#include "cxx/rtti/hierarchy.hpp"
#include <set>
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
	qstring field_of;		/**< Struct whose typed field the object is
							   loaded from (`effect->object`), or empty */
	int64 field_off = 0;	/**< Offset of that field */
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
 * @brief What an object may be: (class typeinfo, offset of the subobject the
 * pointer points to)
 */
typedef std::set<std::pair<ea_t, sval_t>> class_set_t;

/**
 * @brief One function a virtual call may reach
 */
struct vtarget_t {
	ea_t func = BADADDR;   /**< The function, after an adjustor thunk */
	sval_t this_delta = 0; /**< Added to `this` by the thunk in the slot */
	ea_t cls = BADADDR;	   /**< Class whose vtable holds it */
	sval_t sub = 0;		   /**< Subobject its `this` points to */
};

/**
 * @brief Index of every RTTI vtable and the slots that hold each function
 */
class devirt_t {
public:
	/**
	 * @brief Indexes the vtables of @p classes; both must outlive this
	 *
	 * @param ctors The constructors of each class, for what their members
	 *              hold; may be null
	 */
	void build(const rtti::class_hierarchy& classes,
		const ctor_index_t* ctors = nullptr);

	/**
	 * @brief What `this` of @p func may be by the vtable slots holding it
	 */
	class_set_t classes_of(ea_t func) const;

	/**
	 * @brief Whether @p e is `this` of @p cf plus a constant @p k
	 */
	static bool this_plus(cfunc_t* cf, cexpr_t* e, sval_t& k);

	/**
	 * @brief The functions the virtual call @p call in @p cf may reach
	 *
	 * @param how  Receives how they were found (`this of C`, `declared X`) or
	 *             why none were
	 * @param hint Class of the object known otherwise (the shape of its
	 *             taint), used when its declared type says nothing
	 * @param self What `this` of @p cf may be, known from its callers
	 * @return Distinct targets; empty if the call is not resolved
	 */
	std::vector<vtarget_t> resolve(cfunc_t* cf, cexpr_t* call,
		qstring* how = nullptr, const char* hint = nullptr,
		const class_set_t* self = nullptr) const;

	/** @brief Number of vtables indexed */
	size_t size() const { return sub_of_.size(); }

private:
	const rtti::class_hierarchy* h_ = nullptr;
	const ctor_index_t* ctors_ = nullptr;
	std::map<ea_t, ea_t> class_of_ctor_; /**< Constructor -> its class */
	/** (class, offset) -> what its constructors store there */
	mutable std::map<std::pair<ea_t, sval_t>, class_set_t> members_;
	std::map<ea_t, sval_t> sub_of_; /**< Vtable -> its subobject offset */
	std::map<ea_t, size_t> extent_; /**< Vtable -> number of slots */
	/** Function -> (vtable, slot) holding it directly */
	std::multimap<ea_t, std::pair<ea_t, size_t>> slots_of_;

	/** @brief The vtable of class @p ti for its subobject at @p sub */
	ea_t vtable_at(ea_t ti, sval_t sub) const;

	/** @brief Adds slot @p idx of @p vt to @p out, unless empty or pure */
	void add_slot(ea_t vt, size_t idx, std::vector<vtarget_t>& out) const;

	/** @brief The demangled name of class @p ti */
	qstring class_name(ea_t ti) const;

	/**
	 * @brief What the constructors of class @p ti (or of its base holding
	 * the member) store at `this + off`
	 */
	const class_set_t& member_classes(ea_t ti, sval_t off) const;

	/**
	 * @brief What the pointer @p e of @p cf points to: an object built there,
	 * or returned by a call, followed @p depth levels so far
	 *
	 * @param defs The locals of @p cf assigned once
	 */
	void expr_classes(cfunc_t* cf, cexpr_t* e, const void* defs, int depth,
		class_set_t& out) const;

	/**
	 * @brief What the local @p var of @p cf points to, at subobject @p k:
	 * its vptr is stored into it, a constructor is called on it, or it is
	 * assigned from a call
	 */
	void var_classes(cfunc_t* cf, int var, const void* defs, int depth,
		sval_t k, class_set_t& out) const;

	/**
	 * @brief What the callers of @p func pass as argument @p pos, at
	 * subobject @p k: `JuceAudioProcessor(createPluginFilter())`
	 */
	void param_classes(
		ea_t func, size_t pos, int depth, sval_t k, class_set_t& out) const;

	/** (struct, offset) -> what constructors store in that typed field */
	mutable std::map<std::pair<qstring, int64>, class_set_t> fields_;
	mutable bool fields_built_ = false;

	/**
	 * @brief Indexes the typed fields every constructor stores an object
	 * into: `this->cEffect.object = this` gives `AEffect::object`
	 */
	void build_fields() const;

	/**
	 * @brief Candidates from what constructors store in the typed field the
	 * object is loaded from, and the subclasses of those classes
	 */
	bool from_field(const vcall_t& vc, size_t idx, std::vector<vtarget_t>& out,
		qstring* how) const;

	/** @brief Candidates from the declared class of the object */
	bool from_declared(const vcall_t& vc, size_t idx,
		std::vector<vtarget_t>& out, qstring* how) const;
};

} // namespace rv::vtbl

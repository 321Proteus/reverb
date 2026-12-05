#pragma once

/**
 * @file vcall.hpp
 * @brief Virtual calls as read from the ctree: the object, the vptr and the
 * slot a function pointer is loaded from
 */
#include <hexrays.hpp>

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

} // namespace rv::vtbl

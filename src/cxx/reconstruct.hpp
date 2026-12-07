#pragma once

/**
 * @file reconstruct.hpp
 * @brief Entry point of vtable reconstruction.
 */

#include "cxx/objects/ctors.hpp"
#include "cxx/rtti/hierarchy.hpp"
#include <pro.h>

namespace rv::vtbl {

/**
 * @brief Forces the interface of a vtable in the next reconstruction, for
 * what format modules know without RTTI
 *
 * @param vt        Vtable address point
 * @param vtbl_type Name of the `_vtbl` type
 */
void pin(ea_t vt, const char* vtbl_type);

/**
 * @brief Adds the vtables of @p classes and the pinned ones, types them and
 * labels their slots: by the loaded type decls, `vfuncN` past them; then
 * labels the constructors and destructors
 *
 * @param ctors Receives the constructors found, may be null
 */
void reconstruct(const rtti::class_hierarchy& classes,
	ctor_index_t* ctors = nullptr, object_index_t* objects = nullptr);

} // namespace rv::vtbl

#pragma once

/**
 * @file ctors.hpp
 * @brief Constructors and destructors of the RTTI classes, found by the
 * vtables they store into `this`
 */
#include "cxx/rtti/hierarchy.hpp"
#include <map>
#include <pro.h>
#include <vector>

namespace rv::vtbl {

/** @brief Class (typeinfo) -> its constructors */
typedef std::map<ea_t, std::vector<ea_t>> ctor_index_t;

/**
 * @brief Names the functions that store a class's primary vtable into
 * `this + 0`
 * `C::C` for constructors, `C::~C` for the one in a slot of C's
 * vtable (the virtual destructor)
 *
 * Only dummy names and REverb's own `C::vfuncN` are replaced. `this` is typed
 * `C *` where the class has a struct type.
 *
 * @param classes The RTTI classes and their vtables
 * @param index   Receives the constructors found, may be null
 */
void label_ctors(
	const rtti::class_hierarchy& classes, ctor_index_t* index = nullptr);

} // namespace rv::vtbl

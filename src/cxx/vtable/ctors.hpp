#pragma once

/**
 * @file ctors.hpp
 * @brief Constructors and destructors of the RTTI classes, found by the
 * vtables they store into `this`
 */
#include "cxx/rtti/hierarchy.hpp"
#include <map>
#include <pro.h>
#include <set>
#include <utility>
#include <vector>

namespace rv::vtbl {

/** @brief Class (typeinfo) -> its constructors */
typedef std::map<ea_t, std::vector<ea_t>> ctor_index_t;

/**
 * @brief What objects of known classes are seen storing into themselves, read
 * without types: `p = new X; *(p + 0x90) = p; *(p + 0x40) = vst2_process`
 *
 * A C struct embedded in an object (the VST2 `AEffect` in `AudioEffect`)
 * shows as a pointer back to the object next to the callbacks that receive
 * the struct.
 */
struct object_index_t {
	/** Class -> (offset, k): `*(obj + offset) = obj + k` */
	std::multimap<ea_t, std::pair<sval_t, sval_t>> self;
	/** Function -> (class, offset): `*(obj + offset) = &function` */
	std::multimap<ea_t, std::pair<ea_t, sval_t>> funcs;
};

/**
 * @brief Names the functions that store a class's primary vtable into
 * `this + 0`
 * `C::C` for constructors, `C::~C` for the one in a slot of C's
 * vtable (the virtual destructor)
 *
 * Only dummy names and REverb's own `C::vfuncN` are replaced. `this` is typed
 * `C *` where the class has a struct type. A function in a destructor slot of
 * the vtable it refers to is a destructor without being decompiled.
 *
 * @param classes The RTTI classes and their vtables
 * @param index   Receives the constructors found, may be null
 * @param objects Receives what the decompiled candidates store into objects
 *                of known classes, may be null
 */
void label_ctors(const rtti::class_hierarchy& classes,
	ctor_index_t* index = nullptr, object_index_t* objects = nullptr);

} // namespace rv::vtbl

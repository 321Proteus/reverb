#pragma once

#include "cxx/rtti/hierarchy.hpp"
#include "cxx/objects/ctors.hpp"
#include <cstdint>
#include <pro.h>

/**
 * @file vst2.hpp
 * @brief VST2 format module.
 */

/** @brief `AEffect::magic`, `'VstP'` */
static constexpr uint32_t VST2_MAGIC = 0x56737450;

namespace rv::vst2 {
/**
 * @brief `VSTPluginMain` or one of its aliases
 *
 * @return Its address, or BADADDR if there is none
 */
ea_t find_entry();

/**
 * @brief Whether @p ea is a pre-2.4 `main` entry, checked by decompiling it
 * with the entry prototype and looking for the `AEffect` it builds
 *
 * The previous type of @p ea is restored if the check fails.
 */
bool check_vst2_ep(ea_t ea);
/** @brief Names the entry point and types the `AEffect` it returns */
void label_entry();

/** @brief Finds the entry point, the `AEffect` instances and the dispatcher */
void scan();

/**
 * @brief Types `AEffect::object` as `AudioEffectX *` (or `AudioEffect *`) when
 * every plugin object the `AEffect`s found point back to derives from it
 *
 * The classes come from @p objects: a class that stores an `AEffect` callback
 * and a pointer to itself at the matching offsets. Replace is applied to the
 * SDK's `void*` and is preceded with an info box. Runs after scan().
 */
void type_object(
	const rtti::class_hierarchy& classes, const vtbl::object_index_t& objects);
} // namespace rv::vst2
#pragma once

/**
 * @file classes.hpp
 * @brief Labeling and reporting of the VST3 classes.
 */
#include "classinfo/model.hpp"
#include <hexrays.hpp>
#include <vector>

namespace rv::vst3 {

/**
 * @brief The structs one function writes
 */
struct class_src_t {
	cfuncptr_t cf;
	std::vector<factory_struct_t> structs;
};

/**
 * @brief Matches each `PClassInfo2` of @p srcs to the `registerClass` call
 * that passes it, names its `createFunc` and pins the vtables of the object it
 * builds
 *
 * A class written by several functions (`getClassInfo`, `getClassInfo2`, ...)
 * is kept once: by its cid, or by its category and name without one.
 */
void label_classes(const std::vector<class_src_t>& srcs);

} // namespace rv::vst3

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
 * @brief Matches each `PClassInfo2` in @p structs to the `registerClass` call
 * in @p cf that passes it, names its `createFunc` and pins the vtables of the
 * object it builds
 */
void label_classes(cfunc_t* cf, const std::vector<factory_struct_t>& structs);

} // namespace rv::vst3

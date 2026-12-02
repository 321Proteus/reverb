#pragma once

/**
 * @file writer.hpp
 * @brief Extraction of the `PFactoryInfo` and `PClassInfo2` structs one
 * function builds.
 */
#include "model.hpp"
#include <hexrays.hpp>
#include <vector>

namespace rv::vst3 {

/**
 * @brief Extracts the factory structs built by @p cf
 */
std::vector<factory_struct_t> extract_factory_structs(cfunc_t* cf);

} // namespace rv::vst3

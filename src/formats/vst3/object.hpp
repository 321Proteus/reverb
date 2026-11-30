#pragma once

/**
 * @file object.hpp
 * @brief Typing of the object a VST3 create function builds.
 */
#include "classinfo/model.hpp"

namespace rv::vst3 {

/**
 * @brief Finds the vtables stored by the create function of @p r and pins their
 * interface types
 *
 * The interface comes from RTTI, or without it from the IIDs `queryInterface`
 * compares. Stores are read from the function itself or from the constructor it
 * calls.
 */
void type_object(const class_rec_t& r);

} // namespace rv::vst3

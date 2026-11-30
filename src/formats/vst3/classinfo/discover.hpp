#pragma once

/**
 * @file discover.hpp
 * @brief The functions that may write a class info, found from the category
 * strings.
 */
#include <pro.h>
#include <vector>

namespace rv::vst3 {

/**
 * @brief The functions that use a category string of the SDK
 *
 * The category is searched as bytes, not as a string item, so a string merged
 * into the tail of another one and a Rust string without terminator are
 * found too:
 * - in data, the functions referring to it, directly or through one pointer;
 * - in code, its first 8 bytes as an immediate,
 *   `mov rax, 'oM oiduA'` of a `strcpy` the compiler inlined.
 *
 * @return Function starts, in address order
 */
std::vector<ea_t> category_users();

} // namespace rv::vst3

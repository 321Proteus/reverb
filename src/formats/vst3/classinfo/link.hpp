#pragma once

/**
 * @file link.hpp
 * @brief Linking a class info to the function that creates its object.
 */
#include "model.hpp"
#include "decomp/call.hpp"
#include <vector>

namespace rv::vst3 {

/**
 * @brief Finds the `registerClass` call that passes @p s: the call that passes
 * @p s and a code address, which is the create function
 *
 * @param calls Calls of the factory function
 * @param s     The `PClassInfo2`
 * @param r     Receives `callee` and `create`
 * @return false if no call matches
 */
bool find_register_call(const std::vector<call_t>& calls,
	const factory_struct_t& s, class_rec_t& r);

} // namespace rv::vst3

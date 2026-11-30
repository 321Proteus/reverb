#pragma once

/**
 * @file lower.hpp
 * @brief Constructor calls of the class and factory infos, turned into the
 * stores they make.
 */
#include "collector.hpp"
#include "decomp/call.hpp"
#include <vector>

namespace rv::vst3 {

/**
 * @brief Lowers the calls of the function into stores
 *
 * Calls are in visit order, so the uid in effect is the last builder before
 * each constructor.
 */
void lower_call_args(
	factory_collector_t& col, const std::vector<call_t>& calls);

/**
 * @brief Whether @p vendor, @p url and @p email read like a `PFactoryInfo`
 *
 * Rejects strings that line up by chance: a URL as the vendor, a mangled name
 * as the URL, an email without `@`.
 */
bool plausible_factory_info(
	const qstring& vendor, const qstring& url, const qstring& email);

} // namespace rv::vst3

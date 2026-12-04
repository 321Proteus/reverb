#pragma once

/**
 * @file layout.hpp
 * @brief The layouts of `PClassInfo2` and `PFactoryInfo`, and the category
 * strings.
 */
#include "db/types.hpp"
#include <pro.h>
#include <vector>

namespace rv::vst3 {

/**
 * @brief Loads the resolved members of `PClassInfo2`
 */
bool class_info_layout(layout_t& out);

/**
 * @brief Loads the resolved members of `PFactoryInfo`
 */
bool factory_info_layout(layout_t& out);

/**
 * @brief The category strings of the SDK
 */
std::vector<const char*> known_categories();

/**
 * @brief Whether @p s is one of the category strings of the SDK
 */
bool is_known_category(const qstring& s);

} // namespace rv::vst3

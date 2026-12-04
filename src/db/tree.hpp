#pragma once

/**
 * @file tree.hpp
 * @brief Trees of the views stored in the database.
 */
#include "ui/widgets/tree.hpp"
#include <vector>

namespace rv {

/**
 * @brief Stores @p nodes under the netnode @p node, replacing what was there
 */
void store_tree(const char* node, const std::vector<ui::tree_node_t>& nodes);

/**
 * @brief Loads the tree stored under the netnode @p node into @p out
 *
 * @return false if there is none, or it was stored in another format
 */
bool load_tree(const char* node, std::vector<ui::tree_node_t>& out);

} // namespace rv

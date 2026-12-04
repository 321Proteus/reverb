#pragma once

/**
 * @file graph.hpp
 * @brief Graphs of the views stored in the database.
 */
#include "ui/widgets/graph_view.hpp"

namespace rv {

/**
 * @brief Stores @p m under the netnode @p node, replacing what was there
 */
void store_graph(const char* node, const ui::graph_model_t& m);

/**
 * @brief Loads the graph stored under the netnode @p node into @p out
 *
 * @return false if there is none, or it was stored in another format
 */
bool load_graph(const char* node, ui::graph_model_t& out);

} // namespace rv

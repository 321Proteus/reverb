#pragma once

/**
 * @file signal_view.hpp
 * @brief The "REverb audio signal propagation" view: the taint results as a
 * graph or a tree, docked next to the plugin report.
 *
 * Like IDA's text and graph views, a right-click switches between the two;
 * the choice is remembered.
 */
#include "ui/widgets/graph_view.hpp"
#include "ui/widgets/tree.hpp"
#include <vector>

namespace rv::signal_view {

/** @brief Title of the graph */
inline constexpr const char* TITLE = "REverb audio signal propagation";

/** @brief Title of the tree */
inline constexpr const char* TREE_TITLE =
	"REverb audio signal propagation (tree)";

/** @brief Registers the subview action and the switches */
void init(int icon);

/** @brief Closes the view and removes the actions */
void term();

/**
 * @brief Shows the results of a scan and stores them in the database
 */
void publish(std::vector<ui::tree_node_t> tree, ui::graph_model_t graph);

/**
 * @brief Opens the view as a tab of the plugin report, once the current event
 * has returned; does nothing without results
 *
 * Queue it after the report's own show_later(), so the report is open first.
 */
void show_later();

/** @brief Forgets the results and removes the stored ones, e.g. when a scan
 * found no seeds */
void clear_stored();

/**
 * @brief Loads the results stored in the database
 *
 * @return false if there are none
 */
bool load();

/** @brief Refreshes the view when it is the widget @p w that was shown */
void on_visible(TWidget* w);

/** @brief Adds the switch to the other view to the context menu of @p w */
void on_popup(TWidget* w, TPopupMenu* popup);

/** @brief Refreshes the view later when it shows the name at @p ea */
void on_renamed(ea_t ea);

/** @brief Refreshes the view once the current event has returned */
void refresh_later();

/** @brief Closes the view and forgets the results */
void close();

} // namespace rv::signal_view

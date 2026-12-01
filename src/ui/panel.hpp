#pragma once

class TWidget; // IDA's widget (kernwin.hpp)

/**
 * @file panel.hpp
 * @brief The REverb panel: a viewer of the report in IDA's subviews.
 */
namespace rv::panel {

/** @brief Title of the panel, also the name of its widget */
inline constexpr const char* TITLE = "REverb plugin report";

/** @brief The REverb icon, -1 if it could not be loaded */
int icon();

/** @brief Registers the subview action and its menu entry */
void init();

/** @brief Closes the panel and removes the action */
void term();

/** @brief Opens the panel, or refreshes it and brings it to front */
void show();

/** @brief show() once the current event has returned, e.g. from an IDB callback
 */
void show_later();

/** @brief Rebuilds the open panel from the report and the database */
void refresh();

/** @brief refresh() once the current event has returned, e.g. from an IDB
 * callback. Many calls before it runs make one refresh */
void refresh_later();

/** @brief Refreshes the panel when it is the widget @p w that was shown */
void on_visible(TWidget* w);

/** @brief Closes the panel */
void close();

} // namespace rv::panel

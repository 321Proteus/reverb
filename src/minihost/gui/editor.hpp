#pragma once
#include <string>

/**
 * @file editor.hpp
 * @brief The plugin's editor in a window of its own: opened at start (unless
 * --no-gui) or with the 'gui' command, on the main thread
 */
namespace rv::host {

class PluginHost;

/**
 * @brief Opens the plugin's editor in a new window titled @p title
 * @return false, after logging why, if it didn't open
 */
bool open_editor_window(PluginHost& host, const std::string& title);

/** @brief Closes the editor, then its window */
void close_editor_window(PluginHost& host);

bool editor_window_open();

/** @brief For the main loop: closes the editor once the user closed its window
 */
void editor_window_tick(PluginHost& host);

/**
 * @brief For the format hosts: the plugin asks for a new editor size
 * @return false if no editor window is open
 */
bool resize_editor_window(int width, int height);

} // namespace rv::host

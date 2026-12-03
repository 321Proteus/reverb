#pragma once

/**
 * @file controller.hpp
 * @brief The REverb controller is a floating IDA window with a clickable piano
 * that plays notes or signals on reverb-minihost by sending the commands "note"
 * and "signal"
 */
namespace rv::controller {

/** @brief Opens or closes the controller view */
void toggle();

/** @brief Closes the controller (on plugin unload) */
void close();

/**
 * @brief A status line from reverb-minihost (an "@" line, without the "@"):
 * clip progress for the controller. "reset" when it disconnects.
 */
void status(const char* line);

} // namespace rv::controller

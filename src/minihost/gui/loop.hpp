#pragma once
/**
 * @file loop.hpp
 * @brief What the per-OS window files share with loop.cpp
 */
namespace rv::host::gui::detail {

/** @brief Runs the due timers; ms until the next one, -1 when there is none */
int run_timers();

/**
 * @brief Waits up to @p ms for the OS's events (and watched descriptors),
 * and dispatches those that came; implemented per OS
 */
void wait_events(int ms);

} // namespace rv::host::gui::detail

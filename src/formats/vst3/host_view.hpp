#pragma once
/**
 * @file host_view.hpp
 * @brief What reverb-minihost gives a VST3 editor (IPlugView): the frame
 * that resizes its window and, on Linux, the run loop it runs on
 */
#include "host_abi.hpp"

namespace rv::vst3::abi {

/**
 * @brief The editor's IPlugFrame: resizeView resizes the window. On Linux,
 * it also answers for IRunLoop, whose descriptors and timers the minihost's
 * main loop runs (see minihost/gui/gui.hpp)
 */
extern IPlugFrame g_frame;

/** @brief Unregisters what the plugin left on the run loop */
void clear_run_loop();

} // namespace rv::vst3::abi

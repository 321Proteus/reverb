#pragma once

/**
 * @file crash.hpp
 * @brief Crash reports: when the minihost crashes outside a debugger, the
 * log gets the cause and the stack, each frame as module+offset and as the
 * address IDA shows in a database of that module (loaded at its default
 * base), so it can be looked up at once.
 *
 * Under a debugger, the debugger sees the crash first; the report only comes
 * if the exception is passed on to the minihost.
 */
#include <string>

namespace rv::host {

/**
 * @brief Installs the handlers (signals, or the unhandled exception filter
 * on Windows). Call early on the main thread, and again after the plugin
 * loads: a plugin may have put its own filter in place.
 * @param plugin_binary the plugin's module, marked in the reports
 */
void install_crash_handler(const std::string& plugin_binary);

/**
 * @brief Gives the calling thread a stack for the handler, so a stack
 * overflow is reported too (POSIX; nothing on Windows)
 */
void prepare_thread_for_crashes();

/**
 * @brief Writes @p line to every log output (see rv_host_log) without a lock
 * or an allocation: safe while crashing. Defined in host.cpp.
 */
void crash_log(const char* line);

} // namespace rv::host

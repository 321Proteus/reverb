#pragma once

/**
 * @file cli.hpp
 * @brief The "REverb" command line in IDA's Output window: what's typed there
 * goes to reverb-minihost, with history and Tab completion from IDA
 */
namespace rv::debug {

/**
 * @brief Shows or hides the command line: shown while a minihost is
 * connected
 * Same-state subsequent calls are safe
 */
void show_cli(bool on);

} // namespace rv::debug

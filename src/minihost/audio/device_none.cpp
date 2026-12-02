#include "audio.hpp"

/**
 * @file device_none.cpp
 * @brief stub open_device() for an OS without an audio backend
 */
namespace rv::host::audio {

std::unique_ptr<Output> open_device(Stream&, std::string* err) {
	if (err) *err = "no audio backend for this OS yet";
	return nullptr;
}

double device_rate() { return 0; }

} // namespace rv::host::audio

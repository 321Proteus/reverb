#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

/**
 * @file clip.hpp
 * @brief What the plugin is fed: clips of audio for its inputs and notes,
 * made from the `signal` and `note` commands and played by the Engine
 */
namespace rv::host::audio {

constexpr double TWO_PI = 6.283185307179586;
constexpr double MAX_DURATION = 60000;

/**
 * @brief A basic piece of stereo audio that can be played one or more times, or
 * a note held for the first half of it
 */
struct Clip {
	std::string name;	 ///< The spec, with the defaults filled in
	std::string source;	 ///< A clip's path as given, empty for others
	uint32_t frames = 0; ///< How long it plays

	// Audio: frames samples each, or period samples repeated for frames
	std::vector<float> left, right;
	uint32_t period = 0; ///< 0 when the audio isn't repeated

	// Frames stored
	uint32_t stored() const { return period != 0 ? period : frames; }

	// A note: on at frame 0, off at note_off
	int16_t key = -1;
	float velocity = 0.f;
	uint32_t note_off = 0;

	bool is_note() const { return key >= 0; }
};

/**
 * @brief Renders a basic signal, @p spec :
 *
 * `sine[:LEN_MS[:HZ[:DBFS]]]`
 * `impulse[:LEN_MS[:DBFS]]`
 * `noise[:LEN_MS[:DBFS]]`
 * Empty fields take defaults.
 * @return nullptr with the reason in @p err for a spec it can't use
 */
std::shared_ptr<const Clip> make_signal(
	const std::string& spec, double sample_rate, std::string* err);

/**
 * @brief A note from `KEY[:LEN_MS[:VELOCITY]]`, KEY being 0..127 or a name
 * such as C4 (60), F#3 or Bb2
 * @return nullptr with the reason in @p err for a spec it can't use
 */
std::shared_ptr<const Clip> make_note(
	const std::string& spec, double sample_rate, std::string* err);

/**
 * @brief A WAV file as a clip: 8 to 32-bit PCM or 32/64-bit float, mono (to
 * both sides) or more (the first two channels), up to 600 s, @p gain_db
 * applied. Its sample rate isn't converted. Logs what it read (wav.cpp).
 * @return nullptr with the reason in @p err for a file it can't use
 */
std::shared_ptr<const Clip> load_wav(const std::string& path,
	double sample_rate, std::string* err, double gain_db = 0.0);

} // namespace rv::host::audio

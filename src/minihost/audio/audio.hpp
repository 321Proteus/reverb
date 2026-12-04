#pragma once
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

/**
 * @file audio.hpp
 * @brief The plugin's output's transport to the OS.
 * The engine writes each block into a Stream, and an Output reads it on its own
 * clock
 *
 * The engine thread is the only writer and the Output thread (an audio
 * device's callback) the only reader. A plugin stopped in the debugger leaves
 * the stream empty, and the reader fades to silence instead of waiting
 */
namespace rv::host::audio {

/** @brief The default level */
constexpr double DEFAULT_VOLUME = -12.0;

/**
 * @brief A ring of stereo frames between a plugin and the speakers
 */
class Stream {
public:
	// Room for a few blocks of @p block_size, at least ~50 ms, of which
	// the writer keeps ahead() queued
	Stream(double sample_rate, uint32_t block_size);
	Stream(const Stream&) = delete;
	Stream& operator=(const Stream&) = delete;

	double sample_rate() const { return rate_; }

	// Frames write() takes now
	uint32_t writable() const;

	// Frames queued and not yet read
	uint32_t queued() const;

	// How many frames the writer keeps queued (two blocks at least)
	uint32_t ahead() const { return ahead_; }

	/**
	 * @brief Queues @p frames frames.
	 *
	 * NaN and infinite samples are written as 0
	 * @param frames at most writable()
	 * @return how many samples weren't finite
	 */
	uint32_t write(const float* left, const float* right, uint32_t frames);

	/** @brief Whether the writer is running blocks: the reader running dry
	 * counts as an underrun only then (not while paused)
	 */
	void set_flowing(bool f) { flowing_ = f; }

	/**
	 * @brief Fills @p frames interleaved frames of @p channels channels (the
	 * first two get left and right, the rest silence) with the queued audio,
	 * at the volume and clipped to +-1. Missing frames fade to silence, and
	 * the audio after them fades back in, so neither clicks.
	 */
	void read(float* out, uint32_t frames, uint32_t channels);

	// Any thread

	void set_volume_db(double db);
	double volume_db() const { return volume_db_; }
	void set_muted(bool m) { muted_ = m; }
	bool muted() const { return muted_; }
	uint64_t underruns() const { return underruns_; }

private:
	double rate_;
	std::vector<float> buf_; ///< Interleaved left/right
	uint64_t mask_;			 ///< Frames in buf_, minus one (a power of two)
	uint32_t ahead_;		 ///< See ahead()
	std::atomic<uint64_t> write_pos_{ 0 }, read_pos_{ 0 }; ///< In frames

	std::atomic<double> volume_db_{ DEFAULT_VOLUME };
	std::atomic<float> target_gain_{ 0.f };
	std::atomic<bool> muted_{ false };
	std::atomic<bool> flowing_{ false };
	std::atomic<uint64_t> underruns_{ 0 };

	// The reader's own state
	float gain_ = 0.f;	 ///< Smoothed toward target_gain_
	float fade_ = 0.f;	 ///< 0..1: back in after missing frames
	float last_[2] = {}; ///< The last frame played, decayed when missing
	bool dry_ = false;	 ///< The last read ran out of frames
	float fade_step_, decay_, smooth_;
};

/** @brief Where a stream's audio goes, read on a thread of its own */
class Output {
public:
	virtual ~Output() = default;
	/// For the log: the device name, or what stands in for one
	virtual std::string describe() const = 0;
	/// True for an audio device, false for the clock that drops the audio
	virtual bool audible() const = 0;
};

/**
 * @brief The OS's default output device, playing @p stream
 * @return nullptr with the reason in @p err when there's none (no backend,
 * no library, no device)
 */
std::unique_ptr<Output> open_device(Stream& stream, std::string* err);

/**
 * @brief The default output device's sample rate, 0 when there's no device
 * (or no backend). Can be overridden by --rate
 */
double device_rate();

/**
 * @brief Reads @p stream every @p block_size frames on a steady clock, as a
 * device would, and drops the audio: the engine's pacing without a device
 */
std::unique_ptr<Output> open_clock(Stream& stream, uint32_t block_size);

} // namespace rv::host::audio

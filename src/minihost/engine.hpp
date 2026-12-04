#pragma once
#include "audio/audio.hpp"
#include "host.hpp"
#include "audio/clip.hpp"
#include <atomic>
#include <cstdint>
#include <mutex>
#include <thread>

/**
 * @file engine.hpp
 * @brief Drives a PluginHost's processing from an audio thread: clips of
 * audio and notes in (audio/clip.hpp), the main output out to the audio device
 * (see audio/audio.hpp)
 */
namespace rv::host {

struct EngineOptions {
	ProcessSetup setup;
	/// Paces the blocks like an audio device would; off runs them flat out,
	/// with no audio output
	bool realtime = true;
	/// Plays the output on the default device
	bool audio = true;
	double tempo = 120;
};

/**
 * @brief The audio thread and its controls
 *
 * The thread runs blocks while it has a budget: play() makes it unlimited,
 * pause() zero, run_blocks() a number of blocks. The controls are safe to call
 * from any thread.
 */
class Engine {
public:
	Engine(PluginHost& host, const EngineOptions& opts);
	~Engine();
	Engine(const Engine&) = delete;
	Engine& operator=(const Engine&) = delete;

	/// Activates the plugin and starts the audio thread, paused
	bool start();
	/// Stops the audio thread and deactivates the plugin
	void stop();

	void play() { budget_ = -1; }
	void pause() { budget_ = 0; }
	void run_blocks(int64_t n) { budget_ = n > 0 ? n : 0; }
	/// True while blocks are being run
	bool busy() const { return budget_ != 0; }

	/// Logs the state, blocks run, the recent output peak and the audio
	/// output
	void describe() const;

	/// The audio output's volume and mute; null when not in real time
	audio::Stream* stream() { return stream_.get(); }

	double sample_rate() const { return opts_.setup.sample_rate; }

	/// Where a clip plays: an input (the main one or the sidechain) or the
	/// notes
	enum Target { MAIN, SIDE, NOTE, TARGETS };

	/**
	 * @brief Plays @p clip once on @p t from the next block, replacing what
	 * plays there; null stops @p t. Logs it.
	 */
	void play(Target t, std::shared_ptr<const audio::Clip> clip);
	/**
	 * @brief Plays the clip of the last play() @p n times in all (0 means
	 * indefinitely), starting it over when it's done. Cancelled by end_loop()
	 */
	void loop(int64_t n);
	/// Every target stops looping once its current pass is done
	void end_loop();

	// Where a target's clip is, as of the last block
	struct Progress {
		bool playing = false;
		uint32_t pos = 0, frames = 0;
		std::string source; ///< A WAV clip's path, else its name
	};
	Progress progress(Target t) const;

private:
	/// A clip being played on a target: the audio thread's own
	struct Player {
		std::shared_ptr<const audio::Clip> clip;
		bool playing = false;
		uint32_t pos = 0;	   ///< In the clip
		int64_t pass = 1;	   ///< Which time through
		int64_t passes = 1;	   ///< 0: until endloop
		bool sounding = false; ///< A note is on
	};

	/// A play(), loop() or end_loop() for the audio thread
	struct InputCommand {
		enum Kind { PLAY, LOOP, END_LOOP } kind;
		Target target;
		std::shared_ptr<const audio::Clip> clip;
		int64_t n;
	};

	void thread_main();
	void queue(InputCommand c);
	/// The queued commands, applied to players_ before a block
	void apply_input_commands();
	void make_block(uint32_t frames, std::vector<NoteEvent>* notes);
	/// Fills @p l and @p r from @p p, or the notes for a note clip
	void render(Player& p, float* l, float* r, uint32_t frames,
		std::vector<NoteEvent>* notes);

	/// Waits for room for a block in the stream; false when told to quit
	bool wait_for_room();

	PluginHost& host_;
	EngineOptions opts_;
	std::unique_ptr<audio::Stream> stream_; ///< Null when not realtime
	std::unique_ptr<audio::Output> output_;
	std::string output_name_; ///< For describe()
	std::thread thread_;
	bool active_ = false;

	std::atomic<bool> quit_{ false };
	std::atomic<int64_t> budget_{ 0 }; ///< <0 unlimited, 0 paused
	std::atomic<uint64_t> blocks_{ 0 };
	std::atomic<float> peak_{ 0.f }; ///< Of the last second or two of output
	std::atomic<bool> started_{ false }; ///< start_processing() succeeded

	std::vector<float> main_l_, main_r_, side_l_, side_r_;
	const float* main_in_[2] = {};
	const float* side_in_[2] = {};
	std::vector<float> out_l_, out_r_; ///< The main output, for the stream
	float* out_[2] = {};

	Player players_[TARGETS];
	mutable std::mutex input_mutex_;
	std::vector<InputCommand> pending_; ///< Under input_mutex_
	/// What describe() shows, copied from players_ after a block; under
	/// input_mutex_
	Player shown_[TARGETS];
	/// The target of the last play() with a clip, for loop(); -1 for none
	int last_target_ = -1;
};

} // namespace rv::host

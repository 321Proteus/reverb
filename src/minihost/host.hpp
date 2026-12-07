#pragma once
#include "core/identity.hpp"
#include "core/reverb.hpp"
#include "platform.hpp"
#include <cstdint>
#include <string>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

/**
 * @file host.hpp
 * @brief The per-format host interface of reverb-minihost.
 */

/**
 * @brief reverb-minihost's counterpart of rv_log: one flushed line on stdout,
 * in the log file when one is set (see rv::host::set_log_file()) and on the
 * plugin's channel when connected (see rv::host::connect_channel())
 */
#if defined(__GNUC__) || defined(__clang__)
__attribute__((format(printf, 1, 2)))
#endif
void rv_host_log(const char* fmt, ...);

/**
 * @brief A machine-readable line for REverb, such as a clip's
 * progress: sent as "@LINE" on the channel only. The plugin hands it to the
 * controller instead of the log.
 */
void rv_host_status(const std::string& line);

namespace rv::host {

namespace gui {
struct Parent;
}

/**
 * @brief How the user asked for the plugin to be loaded
 */
struct LoadOptions {
	std::string binary_path; ///< The module to load
	/// Its bundle dir (X.vst3, X.clap), or binary_path for a bare module
	std::string bundle_path;
	int class_index = 0; ///< Which class/plugin of a multi-plugin module
};

/**
 * @brief How the engine runs the plugin
 */
struct ProcessSetup {
	double sample_rate = 48000;
	uint32_t block_size = 512; ///< The most frames a block has
};

/**
 * @brief A note on or off for the plugin, inside a block
 */
struct NoteEvent {
	uint32_t offset; ///< Frames from the start of the block
	int16_t key;	 ///< MIDI key
	float velocity;	 ///< 0..1
	bool on;
};

/**
 * @brief One block for PluginHost::process(), made by the engine
 */
struct Block {
	uint32_t frames;
	int64_t sample_pos; ///< Of the first frame, since processing started
	double sample_rate;
	double tempo; ///< BPM, in 4/4
	/// The main input and the sidechain: left and right, @c frames samples
	/// each (see Channels::fill)
	const float* const* main_in;
	const float* const* side_in;
	const NoteEvent* notes; ///< Sorted by offset
	size_t num_notes;
	/// Left and right, @c frames samples each, zeroed: the host copies its
	/// main output there (Channels::copy_to) for the speakers
	float* const* output;

	/// Position of the first frame in quarter notes
	double ppq() const { return sample_pos / sample_rate * tempo / 60.0; }
};

/**
 * @brief Buffers of some channels, for a host to hand to the plugin
 */
class Channels {
public:
	void resize(uint32_t channels, uint32_t frames);
	uint32_t count() const { return uint32_t(ptrs_.size()); }
	float** ptrs() { return ptrs_.data(); }
	/// Copies @p stereo to channels @p from to @p to (excluded): left, right,
	/// left, ...
	void fill(const float* const* stereo, uint32_t frames, uint32_t from = 0,
		uint32_t to = UINT32_MAX);
	void clear(uint32_t frames);
	/// The largest magnitude of the first @p frames of every channel
	float peak(uint32_t frames) const;
	/// Copies the first two channels to @p stereo (a single one to both)
	void copy_to(float* const* stereo, uint32_t frames) const;

private:
	std::vector<std::vector<float>> data_;
	std::vector<float*> ptrs_;
};

/**
 * @brief A parameter, as PluginHost::param() describes it
 */
struct Param {
	uint32_t id = 0;	  ///< What set_param() takes (the index for VST2)
	std::string name;	  ///< With its group (module) when there is one
	std::string text;	  ///< The value as the plugin shows it, with units
	double value = 0;	  ///< Normalized, 0..1
	bool stepped = false; ///< Takes discrete values only
};

/**
 * @brief Parameter changes waiting for the next block queued on the main
 * thread, taken on the audio thread
 */
class ParamQueue {
public:
	struct Change {
		uint32_t id;
		double value; ///< Normalized for VST3, the format's own for CLAP
	};
	void push(uint32_t id, double value) {
		std::lock_guard<std::mutex> lock(mutex_);
		changes_.push_back({ id, value });
	}
	/// Moves the queued changes to @p out, oldest first
	void take(std::vector<Change>* out) {
		out->clear();
		std::lock_guard<std::mutex> lock(mutex_);
		out->swap(changes_);
	}

private:
	std::mutex mutex_;
	std::vector<Change> changes_;
};

/** @brief What the plugin reports about a parameter it changes */
enum class Edit {
	Begin,	///< A gesture starts (a knob is grabbed)
	Change, ///< The value changed
	End,	///< The gesture ends
};

/**
 * @brief The plugin changed parameter @p id, usually from its editor. Safe on
 * any thread: the main loop logs the edits (see log_edits() in params.hpp)
 */
void report_edit(Edit what, uint32_t id);

/**
 * @brief Host data presented to the plugin:
 * VST2: vendor and product strings and vendor version
 * VST3: IHostApplication::getName
 * CLAP: name, vendor and version
 * Set from the command line before the module loads (--host-name,
 * --host-vendor, --host-version)
 */
struct HostIdentity {
	std::string name = spoof::FIELDS[spoof::NAME].fallback;
	std::string vendor = spoof::FIELDS[spoof::VENDOR].fallback;
	std::string version = spoof::FIELDS[spoof::VERSION].fallback;
	std::string executable; ///< Set at start (executable_path())

	/// The member of @p f
	std::string& operator[](spoof::Field f);
	const std::string& operator[](spoof::Field f) const {
		return const_cast<HostIdentity&>(*this)[f];
	}

	/// version as VST2 audioMasterGetVendorVersion: 12.1.5 -> 12150
	int32_t vst2_version() const;
	/// Whether any differs from the minihost's own
	bool spoofed() const;
};

/// The one HostIdentity
HostIdentity& identity();

/// True on the thread that runs main() (see mark_main_thread)
bool on_main_thread();
/// True on the engine's audio thread
bool on_audio_thread();
/// Marks the calling thread as the main one
void mark_main_thread();

/**
 * @brief A format-specific host: runs the module entry point, creates a
 * plugin instance, takes it through its processing lifecycle, and tears it
 * all down in the reverse order
 *
 * The engine calls activate() and deactivate() on the main thread, and
 * start_processing(), process() and stop_processing() on its audio thread.
 */
class PluginHost {
public:
	virtual ~PluginHost() = default;
	virtual Interface format() const = 0;
	/// Runs the entry point and creates the instance
	virtual bool load(SharedLib& lib, const LoadOptions& opts) = 0;
	/// Main thread tick while the plugin is kept alive
	virtual void idle() {}
	/// Prints what the user can interact with (the info command)
	virtual void describe() const {}

	/// Readies the instance to process at @p setup; false if it can't
	virtual bool activate(const ProcessSetup& setup) { return false; }
	/// Before the first process(); false if the plugin refused
	virtual bool start_processing() { return true; }
	/// Runs one block
	/// @return the peak of the plugin's output
	virtual float process(const Block& block) { return 0.f; }
	/// After the last process()
	virtual void stop_processing() {}
	/// Undoes activate()
	virtual void deactivate() {}

	// Parameters and state, on the main thread

	/// How many parameters the plugin has; 0 when it can't tell
	virtual size_t param_count() const { return 0; }
	/// Describes parameter @p index; false if there is none
	virtual bool param(size_t index, Param* out) const { return false; }
	/**
	 * @brief Sets parameter @p id to @p value (normalized): at once when
	 * the plugin allows it, else with the next block
	 * @return false if the plugin can't take it, after logging why
	 */
	virtual bool set_param(uint32_t id, double value) { return false; }
	/// The plugin's state blob; false (after logging why) if it gave none
	virtual bool save_state(std::vector<uint8_t>* out) { return false; }
	/// Hands @p data to the plugin as its state
	virtual bool load_state(const std::vector<uint8_t>& data) { return false; }

	// The editor (GUI), on the main thread; see gui/editor.hpp

	/// True if the plugin has an editor to open
	virtual bool has_editor() const { return false; }
	/**
	 * @brief Creates the editor inside @p parent, at its scale where sizes
	 * are in pixels (Windows)
	 * @param[out] width, height its size, when it tells
	 * @return false (after logging why) if it didn't open
	 */
	virtual bool open_editor(
		const gui::Parent& parent, int* width, int* height) {
		return false;
	}
	/// After open_editor(): true if the user may resize the editor
	virtual bool editor_resizable() const { return false; }
	/**
	 * @brief The user resizes the editor's window to @p width x @p height:
	 * the plugin may adjust the size, then takes it
	 * @param[in,out] width, height the size asked, then the one taken
	 * @return false if it refused: the window keeps its size
	 */
	virtual bool resize_editor(int* width, int* height) { return false; }
	/// Undoes open_editor()
	virtual void close_editor() {}
	/**
	 * @brief The editor's window moved to a screen of another scale
	 * @param[out] width, height the new size
	 * @return true if the new size is set
	 */
	virtual bool set_editor_scale(double scale, int* width, int* height) {
		return false;
	}

	/**
	 * @brief The crash command: asks the plugin for a text through a null
	 * pointer, as a buggy host would, so it crashes in its own code. Logs
	 * the call first.
	 * @return false if there was nothing to call; true if the call returned
	 * (the plugin checked the pointer)
	 */
	virtual bool crash() { return false; }

	/// Undoes load(), also after a partial one
	virtual void unload() = 0;
};

/**
 * @brief Connects to the REverb plugin at @p address. The
 * log goes there too, and each line it sends is passed to @p on_line, on a
 * thread of its own
 * @param address the target address ("127.0.0.1:<port>")
 * @param on_line the callback to execute the sent lines to
 * @return false if the connection failed
 */
bool connect_channel(const std::string& address,
	std::function<void(const std::string&)> on_line);

/**
 * @brief Listens at @p address for the REverb plugin, for a remote target:
 * the plugin connects to it, as it can reach the target's debug server.
 * Until then the log is kept, and sent once it has connected.
 *
 * @param address "ip:port". the ip defaults to 0.0.0.0 (every interface)
 * @param token what the plugin's first line ("hello <token>") must carry
 * @param on_line the callback each line it sends goes to, on a thread of its
 * own
 * @return false if the address can't be listened at
 */
bool listen_channel(const std::string& address, const std::string& token,
	std::function<void(const std::string&)> on_line);

/**
 * @brief Also writes the log to @p path (truncated first): the REverb plugin
 * follows it and shows it in IDA's Output window
 *
 * @return false if the file can't be opened
 */
bool set_log_file(const char* path);

/**
 * @brief Parses a case-insensitive format name
 */
std::optional<Interface> parse_interface(const std::string& name);

/** @brief Turns step mode on or off; off also releases a waiting step */
void set_step_mode(bool on);

/**
 * @brief In step mode, waits for step_next() before @p phase; returns at once
 * otherwise. Safe on any thread; the main thread's run loop keeps going.
 */
void step(const char* phase);

/** @brief Releases the waiting step, false if none was waiting */
bool step_next();

/**
 * @brief The phase a step waits for, or null
 * @param on_main set to whether the main thread is the one waiting
 */
const char* step_waiting(bool* on_main = nullptr);

} // namespace rv::host

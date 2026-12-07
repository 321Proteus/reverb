#pragma once
/**
 * @file ui.hpp
 * @brief The plugin's editor: an LV2 UI, in a binary of its own next to the
 * plugin's, embedded into the minihost's editor window
 *
 * The UI only talks to the plugin through ports: it writes them with the
 * write function, and the host tells it of their values with port_event().
 */
#include "abi.hpp"
#include "formats/lv2/bundle/model.hpp"
#include "minihost/gui/gui.hpp"
#include "minihost/platform.hpp"
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace rv::lv2 {

class Features;

/**
 * @brief Atoms on their way to or from the UI, each for a port: filled on one
 * thread, taken whole on another
 */
class AtomQueue {
public:
	/// Holds @p capacity bytes at most, the records' headers included
	explicit AtomQueue(size_t capacity) : capacity_(capacity) {}

	/// Appends the atom @p atom (header and body, @p size bytes) for port
	/// @p index; false if it doesn't fit
	bool push(uint32_t index, const void* atom, uint32_t size);

	/// Moves the queued records to @p out, oldest first
	void take(std::vector<uint64_t>* out);

	/// Calls @p fn(index, size, atom) for each record of @p records
	template <class Fn>
	static void each(const std::vector<uint64_t>& records, Fn&& fn) {
		for (size_t at = 0; at < records.size();) {
			const uint64_t head = records[at++];
			const uint32_t index = uint32_t(head), size = uint32_t(head >> 32);
			fn(index, size, (const void*)&records[at]);
			at += (size_t(size) + 7) / 8;
		}
	}

private:
	std::mutex mutex_;
	std::vector<uint64_t> records_; ///< 8-byte aligned, as atoms are
	size_t capacity_;
};

class Ui {
public:
	/// What the UI writes to port @p index: its write function's arguments
	using WriteFn = std::function<void(
		uint32_t index, uint32_t size, uint32_t protocol, const void* buffer)>;

	Ui(Features& features, WriteFn on_write);
	~Ui();
	Ui(const Ui&) = delete;
	Ui& operator=(const Ui&) = delete;

	/**
	 * @brief Picks the UI of @p plugin that the minihost can embed: one of
	 * its ui:ui, of this OS's toolkit, with a binary in @p bu. Logs which
	 * @param bundle_dir the bundle's path, with a trailing separator
	 * @param prefer the URI of the UI to take if it fits, or empty
	 * @return false if there is none
	 */
	bool find(const bundle_t& bu, const subject_t& plugin,
		const std::string& bundle_dir, const std::string& prefer = {});

	bool found() const { return ui_ != nullptr; }
	bool is_open() const { return handle_ != nullptr; }
	/// The user may resize it: its Turtle has neither ui:noUserResize nor
	/// ui:fixedSize
	bool resizable() const { return resizable_; }

	/**
	 * @brief Loads the UI's binary (once) and creates the UI in @p parent,
	 * for the plugin @p desc's instance @p instance
	 * @param[out] width, height its size, when it tells
	 * @return false, after logging why, if it didn't open
	 */
	bool open(const host::gui::Parent& parent, const abi::LV2_Descriptor* desc,
		abi::LV2_Handle instance, int* width, int* height);

	/**
	 * @brief The editor's window moved to a screen of @p scale: passed as
	 * ui:scaleFactor when the UI takes options after instantiate()
	 */
	void set_scale(double scale);

	/// The URIDs of the atom protocols: atom:eventTransfer, which
	/// port_event() sends with, and atom:atomTransfer
	uint32_t event_transfer() const { return event_transfer_; }
	uint32_t atom_transfer() const { return atom_transfer_; }

	/**
	 * @brief The user resized the window: the widget takes
	 * @p width x @p height, and the UI is told when it has ui:resize
	 */
	bool resize(int width, int height);

	/// Calls port_event(): the value of port @p index changed
	void port_event(
		uint32_t index, uint32_t size, uint32_t protocol, const void* buffer);

	/// Runs the UI's idle interface: false once the UI asks to be closed
	bool idle();

	/// Destroys the UI; its binary stays loaded until unload()
	void close();

	/// Closes it, and unloads its binary
	void unload();

private:
	bool load_binary();

	static void write(abi::LV2UI_Controller controller, uint32_t port_index,
		uint32_t buffer_size, uint32_t port_protocol, const void* buffer);
	static int resize(abi::LV2UI_Feature_Handle handle, int width, int height);
	static uint32_t port_index(
		abi::LV2UI_Feature_Handle handle, const char* symbol);
	static void touch(
		abi::LV2UI_Feature_Handle handle, uint32_t port_index, bool grabbed);

	Features& features_;
	WriteFn on_write_;

	const subject_t* ui_ = nullptr;		///< In the bundle
	const subject_t* plugin_ = nullptr; ///< Its plugin
	std::string bundle_dir_;
	bool resizable_ = false;

	/// The plugin's options, then ui:scaleFactor and ui:updateRate
	void make_options(double scale);

	host::SharedLib lib_;
	const abi::LV2UI_Descriptor* desc_ = nullptr;
	abi::LV2UI_Handle handle_ = nullptr;
	abi::LV2UI_Widget widget_ = nullptr;
	host::gui::Parent parent_{};
	const abi::LV2UI_Idle_Interface* idle_ = nullptr;
	const abi::LV2UI_Show_Interface* show_ = nullptr;

	// What the features point to
	abi::LV2UI_Resize resize_;
	abi::LV2UI_Port_Map port_map_;
	abi::LV2UI_Touch touch_;
	abi::LV2_Extension_Data_Feature data_access_;
	uint32_t event_transfer_ = 0, atom_transfer_ = 0;
	float scale_ = 1, update_rate_ = 30;
	abi::LV2_Options_Option options_[12] = {};
	abi::LV2_Feature feats_[11];
	const abi::LV2_Feature* list_[12] = {};
};

} // namespace rv::lv2

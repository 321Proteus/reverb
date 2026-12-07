#pragma once
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

/**
 * @file gui.hpp
 * @brief The minihost's windowing: a top-level window for the plugin's
 * editor, and the main thread's event loop with the timers and descriptors
 * plugins register (CLAP timer-support and posix-fd-support, VST3 IRunLoop)
 *
 * One implementation per OS: window_win.cpp, window_mac.mm, window_x11.cpp
 * (libX11 is loaded at run time, so that the minihost still runs on targets
 * without a display). Everything runs on the main thread.
 */
namespace rv::host::gui {

/** @brief The windowing system an editor is embedded with */
enum class Api { Win32, Cocoa, X11 };

/** @brief What an editor is embedded into */
struct Parent {
	Api api;
	void* handle;			 ///< HWND, NSView*, or the X11 Window id
	void* display = nullptr; ///< X11: the Display* of the window
	/// Pixels per logical pixel where sizes are in pixels (Windows: DPI /
	/// 96) 1 elsewhere
	double scale = 1.0;
};

/**
 * @brief Before the plugin loads: makes the process DPI aware where that's
 * the host's choice, so editors are drawn sharp.
 * Frameworks read it when they start.
 * @return how, for the log, null if nothing was set
 */
const char* init_process();

/** @brief A top-level window holding a plugin's editor */
class Window {
public:
	virtual ~Window() = default;
	/// What the editor gets as its parent
	virtual Parent parent() const = 0;
	/// Sets the size of the area the editor fills
	virtual void resize(int width, int height) = 0;
	virtual void show() = 0;
	/**
	 * @brief Lets the user resize the window (on_resizing then takes each
	 * size), or keeps it at the size resize() sets
	 */
	virtual void set_resizable(bool resizable) = 0;
	/**
	 * @brief The user is resizing the window: called with the size of the
	 * area the editor fills, which it may change
	 * @return false to keep the window's size
	 */
	std::function<bool(int* width, int* height)> on_resizing;
	/// Called with the new scale when the window moves to a screen of
	/// another DPI (Windows)
	std::function<void(double scale)> on_scale_changed;
	/// True once the user asked to close it: closing is left to the owner,
	/// as the editor has to go first
	bool close_requested() const { return close_requested_; }

protected:
	bool close_requested_ = false;
};

/**
 * @brief A new window, not shown yet
 * @return null, with @p error set, when there is no display to show it on
 */
std::unique_ptr<Window> create_window(
	const std::string& title, int width, int height, std::string* error);

/**
 * @brief Makes @p child (an NSView*, HWND or X11 Window id, as @p parent's
 * handle) a child of @p parent if it isn't one yet, and shows it: for
 * editors that give their widget to the host to embed (LV2)
 * @param[out] width, height its size, 0 if it can't be told
 */
void embed_child(const Parent& parent, void* child, int* width, int* height);

/**
 * @brief Sets the size of @p child, a widget embed_child() embedded in
 * @p parent: for editors that the host resizes (LV2)
 */
void resize_child(const Parent& parent, void* child, int width, int height);

/**
 * @brief Runs the main thread's events, timers and watched descriptors for
 * about @p ms milliseconds
 */
void pump(int ms);

/** @brief Calls @p fn every @p period_ms from pump(); returns its id (not 0) */
uint32_t add_timer(uint32_t period_ms, std::function<void()> fn);
/** @brief False if @p id isn't a timer */
bool remove_timer(uint32_t id);

enum : uint32_t { kFdRead = 1, kFdWrite = 2, kFdError = 4 };

/**
 * @brief Calls @p fn from pump() when @p fd is ready for one of @p flags
 * @return false where descriptors can't be watched (only Linux watches them)
 */
bool watch_fd(
	int fd, uint32_t flags, std::function<void(int fd, uint32_t flags)> fn);
bool modify_fd(int fd, uint32_t flags);
bool unwatch_fd(int fd);

} // namespace rv::host::gui

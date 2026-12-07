/**
 * @file editor.cpp
 * @brief The editor window's lifecycle, the same for every format
 */
#include "editor.hpp"
#include "gui.hpp"
#include "minihost/host.hpp"
#include <chrono>

namespace rv::host {

static std::unique_ptr<gui::Window> g_window;

// The user's resizing, logged once it settles
using Clock = std::chrono::steady_clock;
constexpr auto kResizeSettled = std::chrono::milliseconds(300);
static struct {
	bool pending = false;
	bool refused = false;
	int width = 0, height = 0;
	Clock::time_point last;
} g_resize;

// Until the editor tells its size
constexpr int kDefaultWidth = 640, kDefaultHeight = 480;

bool open_editor_window(PluginHost& host, const std::string& title) {
	if (g_window) {
		rv_host_log("The editor is already open");
		return true;
	}
	if (!host.has_editor()) {
		rv_host_log("The plugin has no editor");
		return false;
	}

	std::string error;
	g_window = gui::create_window(title, kDefaultWidth, kDefaultHeight, &error);
	if (!g_window) {
		rv_host_log("No editor window: %s", error.c_str());
		return false;
	}

	// Set before opening: the plugin may ask for a size while it opens
	int width = 0, height = 0;
	if (!host.open_editor(g_window->parent(), &width, &height)) {
		g_window.reset();
		rv_host_log("The editor didn't open");
		return false;
	}

	if (width > 0 && height > 0) g_window->resize(width, height);

	// Another screen's DPI: the editor is told, and may give a new size
	g_window->on_scale_changed = [&host](double scale) {
		rv_host_log("editor window scale %.2f", scale);
		int w = 0, h = 0;
		if (host.set_editor_scale(scale, &w, &h)) resize_editor_window(w, h);
	};
	// The user's resizing goes through the plugin, which may adjust it
	const bool resizable = host.editor_resizable();
	g_window->set_resizable(resizable);
	if (resizable) {
		g_window->on_resizing = [&host](int* w, int* h) {
			const bool ok = host.resize_editor(w, h);
			g_resize.pending = true;
			g_resize.refused = !ok;
			g_resize.width = *w;
			g_resize.height = *h;
			g_resize.last = Clock::now();
			return ok;
		};
	}
	g_resize.pending = false;

	g_window->show();
	const double scale = g_window->parent().scale;
	if (scale != 1.0)
		rv_host_log("Editor open (%dx%d at scale %.2f): 'gui close' or its "
					"window's close button closes it",
			width, height, scale);
	else
		rv_host_log("Editor open (%dx%d): 'gui close' or its window's close "
					"button closes it",
			width, height);
	if (resizable)
		rv_host_log("The editor is resizable: drag its window's edges");
	return true;
}

void close_editor_window(PluginHost& host) {
	if (!g_window) return;
	host.close_editor();
	g_window.reset();
	rv_host_log("editor closed ('gui' opens it again)");
}

bool editor_window_open() { return g_window != nullptr; }

void editor_window_tick(PluginHost& host) {
	if (g_window && g_window->close_requested()) close_editor_window(host);

	if (g_window && g_resize.pending &&
		Clock::now() - g_resize.last >= kResizeSettled) {
		g_resize.pending = false;
		if (g_resize.refused)
			rv_host_log("editor resize refused by the plugin");
		else
			rv_host_log(
				"editor resized to %dx%d", g_resize.width, g_resize.height);
	}
}

bool resize_editor_window(int width, int height) {
	if (!g_window || width <= 0 || height <= 0) return false;
	g_window->resize(width, height);
	return true;
}

} // namespace rv::host

/**
 * @file controller.cpp
 * @brief Opens the REverb controller: an IDA container with the REverb icon,
 * filled by the Qt module (src/ui/controller/qt, built next to the plugin). The
 * plugin itself has no Qt dependency: the module is loaded on first use, and
 * only in IDA's GUI.
 */
// channel.hpp first: winsock2.h must come before windows.h
#include "debugger/channel.hpp"
#include "controller.hpp"
#include "core/log.hpp"
#include "debugger/launch.hpp"
#include "ui/views/panel.hpp"
#include "qt/rv_qt.h"
#include <kernwin.hpp>
#include <registry.hpp>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

namespace rv::controller {
namespace {

const char TITLE[] = "REverb controller";

#if defined(_WIN32)
const char MODULE[] = "reverb-qt.dll";
#elif defined(__APPLE__)
const char MODULE[] = "reverb-qt.dylib";
#else
const char MODULE[] = "reverb-qt.so";
#endif

int send(const char* command) {
	if (debug::send_command(command)) return 1;

	rv_log("reverb-minihost is not connected");
	return 0;
}

const char REG_KEY[] = "REverb";

const char* load(const char* key) {
	static qstring value;
	value.clear();
	reg_read_string(&value, key, REG_KEY);
	return value.c_str();
}

void save(const char* key, const char* value) {
	reg_write_string(key, value, REG_KEY);
}

const rv_qt_host_t kHost = { RV_QT_API_VERSION, send, load, save };

rv_qt_status_fn g_status = nullptr;

/// The module's entry, loaded once and kept until IDA exits (unloading Qt
/// code that may have left objects around isn't safe)
rv_qt_controller_fn load_module() {
	static rv_qt_controller_fn fn = nullptr;
	static bool tried = false;
	if (tried) return fn;

	tried = true;

	qstring dir;
	if (!debug::plugin_dir(&dir)) return nullptr;
	char path[QMAXPATH];
	qmakepath(path, sizeof(path), dir.c_str(), MODULE, nullptr);

#ifdef _WIN32
	HMODULE h = LoadLibraryExA(path, nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
	if (h == nullptr) {
		rv_log("Could not load %s (error %lu)", path, GetLastError());
		return nullptr;
	}

	fn = (rv_qt_controller_fn)(void*)GetProcAddress(h, RV_QT_CONTROLLER);
	g_status = (rv_qt_status_fn)(void*)GetProcAddress(h, RV_QT_STATUS);
#else
	void* h = dlopen(path, RTLD_NOW | RTLD_LOCAL);
	if (h == nullptr) {
		rv_log("Could not load %s: %s", path, dlerror());
		return nullptr;
	}

	fn = (rv_qt_controller_fn)dlsym(h, RV_QT_CONTROLLER);
	g_status = (rv_qt_status_fn)dlsym(h, RV_QT_STATUS);
#endif
	if (fn == nullptr) rv_log("%s has no " RV_QT_CONTROLLER, path);
	return fn;
}

} // namespace

void toggle() {
	if (TWidget* w = find_widget(TITLE)) {
		close_widget(w, WCLS_SAVE);
		return;
	}
	if (!is_idaq()) return;

	const rv_qt_controller_fn create = load_module();
	if (create == nullptr) {
		rv_log("The controller needs the Qt module (reverb-qt) next to the "
			   "plugin");
		return;
	}

	TWidget* w = create_empty_widget(TITLE, panel::icon());
	if (w == nullptr) return;
	if (const char* err = create(w, &kHost)) {
		rv_log("Could not open the controller: %s", err);
		close_widget(w, 0);
		return;
	}

	display_widget(w, WOPN_DP_FLOATING | WOPN_DP_SZHINT | WOPN_PERSIST);
}

void close() {
	if (TWidget* w = find_widget(TITLE)) close_widget(w, 0);
}

void status(const char* line) {
	if (g_status != nullptr) g_status(line);
}

} // namespace rv::controller

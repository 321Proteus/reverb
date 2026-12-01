/**
 * @file host_view.cpp
 * @brief The VST3 editor's frame and run loop, as raw vtables
 */
#include "host_view.hpp"
#include "minihost/gui/editor.hpp"
#include "minihost/gui/gui.hpp"
#include "minihost/host.hpp"
#include <algorithm>
#include <vector>

namespace rv::vst3::abi {
namespace {

// Like the other host objects, they live as long as the host does
template <class T> uint32 RV_PLUGIN_API no_ref(T*) { return 1; }

#ifdef __linux__

// What the plugin registered: a handler may hold several descriptors or
// timers, and keeps a reference for each
struct FdEntry {
	IEventHandler* handler;
	int fd;
};
struct TimerEntry {
	ITimerHandler* handler;
	uint32_t id;
};
std::vector<FdEntry> g_fds;
std::vector<TimerEntry> g_timers;

tresult RV_PLUGIN_API loop_qi(IRunLoop* self, const char* iid, void** obj) {
	if (IID_FUnknown == iid || IID_IRunLoop == iid) {
		*obj = self;
		return kResultOk;
	}
	*obj = nullptr;
	return kNoInterface;
}

tresult RV_PLUGIN_API loop_add_fd(IRunLoop*, IEventHandler* h, int fd) {
	if (h == nullptr) return kResultFalse;
	const bool ok = host::gui::watch_fd(fd, host::gui::kFdRead,
		[h](int fd, uint32_t) { h->__vftable->onFDIsSet(h, fd); });
	rv_host_log("IRunLoop::registerEventHandler(%p, fd %d)%s", (void*)h, fd,
		ok ? "" : ": refused");
	if (!ok) return kResultFalse;

	h->__vftable->addRef(h);
	g_fds.push_back({ h, fd });
	return kResultTrue;
}

tresult RV_PLUGIN_API loop_remove_fd(IRunLoop*, IEventHandler* h) {
	for (auto it = g_fds.begin(); it != g_fds.end();) {
		if (it->handler != h) {
			++it;
			continue;
		}
		host::gui::unwatch_fd(it->fd);
		it = g_fds.erase(it);
		h->__vftable->release(h);
	}
	return kResultTrue;
}

tresult RV_PLUGIN_API loop_add_timer(
	IRunLoop*, ITimerHandler* h, uint64_t ms) {
	if (h == nullptr) return kResultFalse;
	const uint32_t id = host::gui::add_timer(
		uint32_t(std::min<uint64_t>(ms, 0xFFFFFFFFu)),
		[h] { h->__vftable->onTimer(h); });
	rv_host_log("IRunLoop::registerTimer(%p, %llu ms)", (void*)h,
		(unsigned long long)ms);

	h->__vftable->addRef(h);
	g_timers.push_back({ h, id });
	return kResultTrue;
}

tresult RV_PLUGIN_API loop_remove_timer(IRunLoop*, ITimerHandler* h) {
	for (auto it = g_timers.begin(); it != g_timers.end();) {
		if (it->handler != h) {
			++it;
			continue;
		}
		host::gui::remove_timer(it->id);
		it = g_timers.erase(it);
		h->__vftable->release(h);
	}
	return kResultTrue;
}

IRunLoop_vtbl g_run_loop_vtbl = { loop_qi, no_ref<IRunLoop>, no_ref<IRunLoop>,
	loop_add_fd, loop_remove_fd, loop_add_timer, loop_remove_timer };
IRunLoop g_run_loop = { &g_run_loop_vtbl };

#endif

tresult RV_PLUGIN_API frame_qi(IPlugFrame* self, const char* iid, void** obj) {
	if (IID_FUnknown == iid || IID_IPlugFrame == iid) {
		*obj = self;
		return kResultOk;
	}
#ifdef __linux__
	if (IID_IRunLoop == iid) {
		*obj = &g_run_loop;
		return kResultOk;
	}
#endif
	*obj = nullptr;
	return kNoInterface;
}

tresult RV_PLUGIN_API frame_resize(
	IPlugFrame*, IPlugView* view, ViewRect* r) {
	if (view == nullptr || r == nullptr) return kResultFalse;
	const int w = r->right - r->left, h = r->bottom - r->top;
	rv_host_log("IPlugFrame::resizeView(%dx%d)", w, h);

	if (!host::on_main_thread() || !host::resize_editor_window(w, h))
		return kResultFalse;
	// The window has the new size: the view follows it
	view->__vftable->onSize(view, r);
	return kResultTrue;
}

IPlugFrame_vtbl g_frame_vtbl = { frame_qi, no_ref<IPlugFrame>,
	no_ref<IPlugFrame>, frame_resize };

} // namespace

IPlugFrame g_frame = { &g_frame_vtbl };

void clear_run_loop() {
#ifdef __linux__
	if (!g_fds.empty() || !g_timers.empty())
		rv_host_log("the plugin left %zu descriptors and %zu timers on the "
					"run loop",
			g_fds.size(), g_timers.size());
	while (!g_fds.empty())
		loop_remove_fd(&g_run_loop, g_fds.front().handler);
	while (!g_timers.empty())
		loop_remove_timer(&g_run_loop, g_timers.front().handler);
#endif
}

} // namespace rv::vst3::abi

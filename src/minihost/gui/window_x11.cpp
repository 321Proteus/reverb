/**
 * @file window_x11.cpp
 * @brief The editor window and the main thread's loop on Linux (X11)
 *
 * libX11 is loaded when the first window opens, not linked: on a target
 * without a display (a server, a TTY) the minihost runs as before. The
 * plugin opens a connection of its own; ours only sees our window's events.
 *
 * The loop polls the X connection and the descriptors plugins watch (CLAP
 * posix-fd-support, VST3 IRunLoop).
 */
#include "gui.hpp"
#include "loop.hpp"
#include "minihost/host.hpp"
#include <algorithm>
#include <cstdlib>
#include <dlfcn.h>
#include <poll.h>
#include <vector>

namespace rv::host::gui {
namespace {

// The part of Xlib used here, declared by hand

struct Display;
typedef unsigned long XWindow;
typedef unsigned long Atom;

constexpr int kConfigureNotify = 22;
constexpr int kClientMessage = 33;
constexpr long kStructureNotifyMask = 1L << 17;
constexpr long kPMinSize = 1L << 4, kPMaxSize = 1L << 5;

struct XClientMessageEvent {
	int type;
	unsigned long serial;
	int send_event;
	Display* display;
	XWindow window;
	Atom message_type;
	int format;
	long l[5];
};

struct XConfigureEvent {
	int type;
	unsigned long serial;
	int send_event;
	Display* display;
	XWindow event;
	XWindow window;
	int x, y;
	int width, height;
	int border_width;
	XWindow above;
	int override_redirect;
};

union XEvent {
	int type;
	XClientMessageEvent xclient;
	XConfigureEvent xconfigure;
	long pad[24];
};

struct XSizeHints {
	long flags;
	int x, y;
	int width, height;
	int min_width, min_height;
	int max_width, max_height;
	int width_inc, height_inc;
	struct {
		int x, y;
	} min_aspect, max_aspect;
	int base_width, base_height;
	int win_gravity;
};

struct XErrorEvent {
	int type;
	Display* display;
	unsigned long resourceid;
	unsigned long serial;
	unsigned char error_code;
	unsigned char request_code;
	unsigned char minor_code;
};

typedef int (*XErrorHandler)(Display*, XErrorEvent*);

struct Xlib {
	int (*InitThreads)();
	Display* (*OpenDisplay)(const char*);
	int (*DefaultScreen)(Display*);
	XWindow (*RootWindow)(Display*, int);
	unsigned long (*BlackPixel)(Display*, int);
	XWindow (*CreateSimpleWindow)(Display*, XWindow, int, int, unsigned,
		unsigned, unsigned, unsigned long, unsigned long);
	int (*DestroyWindow)(Display*, XWindow);
	int (*MapRaised)(Display*, XWindow);
	int (*StoreName)(Display*, XWindow, const char*);
	Atom (*InternAtom)(Display*, const char*, int);
	int (*SetWMProtocols)(Display*, XWindow, Atom*, int);
	int (*Pending)(Display*);
	int (*NextEvent)(Display*, XEvent*);
	int (*Flush)(Display*);
	int (*ConnectionNumber)(Display*);
	int (*ResizeWindow)(Display*, XWindow, unsigned, unsigned);
	XErrorHandler (*SetErrorHandler)(XErrorHandler);
	int (*ReparentWindow)(Display*, XWindow, XWindow, int, int);
	int (*MapWindow)(Display*, XWindow);
	int (*GetGeometry)(Display*, XWindow, XWindow*, int*, int*, unsigned*,
		unsigned*, unsigned*, unsigned*);
	int (*QueryTree)(
		Display*, XWindow, XWindow*, XWindow*, XWindow**, unsigned*);
	int (*Free)(void*);
	int (*SelectInput)(Display*, XWindow, long);
	void (*SetWMNormalHints)(Display*, XWindow, XSizeHints*);
};

Xlib x;
Display* g_display = nullptr;
Atom g_wm_delete = 0;

class X11Window;
std::vector<X11Window*> g_windows;

struct FdWatch {
	int fd;
	uint32_t flags;
	std::function<void(int, uint32_t)> fn;
};
std::vector<FdWatch> g_fds;

// The default handler exits the process; a plugin's bad request shouldn't
int on_x_error(Display*, XErrorEvent* e) {
	rv_host_log("X11 error %u (request %u.%u, resource %lx)", e->error_code,
		e->request_code, e->minor_code, e->resourceid);
	return 0;
}

// Loads libX11 and connects to the display, once
bool open_display(std::string* error) {
	if (g_display != nullptr) return true;

	const char* name = std::getenv("DISPLAY");
	if (name == nullptr || *name == 0) {
		*error = "$DISPLAY is not set (no X server to show it on)";
		return false;
	}

	static void* lib = nullptr;
	if (lib == nullptr) {
		lib = dlopen("libX11.so.6", RTLD_NOW | RTLD_GLOBAL);
		if (lib == nullptr) {
			*error = std::string("can't load libX11: ") + dlerror();
			return false;
		}

		struct Sym {
			void* dst;
			const char* name;
		};
		const Sym syms[] = { { &x.InitThreads, "XInitThreads" },
			{ &x.OpenDisplay, "XOpenDisplay" },
			{ &x.DefaultScreen, "XDefaultScreen" },
			{ &x.RootWindow, "XRootWindow" }, { &x.BlackPixel, "XBlackPixel" },
			{ &x.CreateSimpleWindow, "XCreateSimpleWindow" },
			{ &x.DestroyWindow, "XDestroyWindow" },
			{ &x.MapRaised, "XMapRaised" }, { &x.StoreName, "XStoreName" },
			{ &x.InternAtom, "XInternAtom" },
			{ &x.SetWMProtocols, "XSetWMProtocols" },
			{ &x.Pending, "XPending" }, { &x.NextEvent, "XNextEvent" },
			{ &x.Flush, "XFlush" },
			{ &x.ConnectionNumber, "XConnectionNumber" },
			{ &x.ResizeWindow, "XResizeWindow" },
			{ &x.SetErrorHandler, "XSetErrorHandler" },
			{ &x.ReparentWindow, "XReparentWindow" },
			{ &x.MapWindow, "XMapWindow" }, { &x.GetGeometry, "XGetGeometry" },
			{ &x.QueryTree, "XQueryTree" }, { &x.Free, "XFree" },
			{ &x.SelectInput, "XSelectInput" },
			{ &x.SetWMNormalHints, "XSetWMNormalHints" } };

		for (const Sym& s : syms) {
			void* p = dlsym(lib, s.name);
			if (p == nullptr) {
				*error = std::string("libX11 has no ") + s.name;
				dlclose(lib);
				lib = nullptr;
				return false;
			}
			*(void**)s.dst = p;
		}

		// Before any other Xlib call: plugins may use Xlib from threads
		x.InitThreads();
	}

	g_display = x.OpenDisplay(name);
	if (g_display == nullptr) {
		*error = std::string("can't open the display ") + name;
		return false;
	}

	x.SetErrorHandler(on_x_error);
	g_wm_delete = x.InternAtom(g_display, "WM_DELETE_WINDOW", 0);
	return true;
}

class X11Window final : public Window {
public:
	X11Window(const std::string& title, int width, int height) {
		const int screen = x.DefaultScreen(g_display);
		window_ = x.CreateSimpleWindow(g_display,
			x.RootWindow(g_display, screen), 0, 0, unsigned(width),
			unsigned(height), 0, 0, x.BlackPixel(g_display, screen));
		x.StoreName(g_display, window_, title.c_str());
		x.SetWMProtocols(g_display, window_, &g_wm_delete, 1);
		x.SelectInput(g_display, window_, kStructureNotifyMask);
		width_ = width;
		height_ = height;
		pin_size();
		x.Flush(g_display);
		g_windows.push_back(this);
	}

	~X11Window() override {
		g_windows.erase(std::remove(g_windows.begin(), g_windows.end(), this),
			g_windows.end());
		x.DestroyWindow(g_display, window_);
		x.Flush(g_display);
	}

	Parent parent() const override {
		return { Api::X11, (void*)window_, (void*)g_display };
	}

	void resize(int width, int height) override {
		width_ = width;
		height_ = height;
		pin_size();
		x.ResizeWindow(g_display, window_, unsigned(width), unsigned(height));
		x.Flush(g_display);
	}

	void set_resizable(bool resizable) override {
		resizable_ = resizable;
		pin_size();
		x.Flush(g_display);
	}

	// A new size, from the window manager (the user dragging an edge) or
	// from resize()
	void on_configure(const XConfigureEvent& e) {
		if (e.window != window_ || (e.width == width_ && e.height == height_))
			return;

		int w = e.width, h = e.height;
		if (!resizable_ || !on_resizing || !on_resizing(&w, &h)) {
			w = width_;
			h = height_;
		}
		width_ = w;
		height_ = h;
		// The editor took another size than the window has
		if (w != e.width || h != e.height) {
			x.ResizeWindow(g_display, window_, unsigned(w), unsigned(h));
			x.Flush(g_display);
		}
	}

	void show() override {
		x.MapRaised(g_display, window_);
		x.Flush(g_display);
	}

	// The window manager's close button
	void on_client_message(const XClientMessageEvent& e) {
		if (e.window == window_ && Atom(e.l[0]) == g_wm_delete)
			close_requested_ = true;
	}

private:
	/// Asks the window manager to keep a fixed window at its size
	void pin_size() {
		XSizeHints hints{};
		if (!resizable_) {
			hints.flags = kPMinSize | kPMaxSize;
			hints.min_width = hints.max_width = width_;
			hints.min_height = hints.max_height = height_;
		}
		x.SetWMNormalHints(g_display, window_, &hints);
	}

	XWindow window_ = 0;
	int width_ = 0, height_ = 0; ///< The editor's size
	bool resizable_ = false;
};

void dispatch_x_events() {
	while (x.Pending(g_display) > 0) {
		XEvent e;
		x.NextEvent(g_display, &e);
		if (e.type == kConfigureNotify) {
			for (X11Window* w : std::vector<X11Window*>(g_windows))
				w->on_configure(e.xconfigure);
		}
		if (e.type != kClientMessage) continue;
		for (X11Window* w : std::vector<X11Window*>(g_windows))
			w->on_client_message(e.xclient);
	}
}

short poll_events(uint32_t flags) {
	return short(((flags & kFdRead) ? POLLIN : 0) |
				 ((flags & kFdWrite) ? POLLOUT : 0) |
				 ((flags & kFdError) ? POLLERR : 0));
}

uint32_t fd_flags(short revents) {
	return ((revents & (POLLIN | POLLHUP)) ? kFdRead : 0) |
		   ((revents & POLLOUT) ? kFdWrite : 0) |
		   ((revents & (POLLERR | POLLNVAL)) ? kFdError : 0);
}

} // namespace

const char* init_process() { return nullptr; }

void embed_child(const Parent& parent, void* child, int* width, int* height) {
	*width = *height = 0;
	if (g_display == nullptr) return;

	const XWindow w = XWindow(uintptr_t(child));
	const XWindow into = XWindow(uintptr_t(parent.handle));

	XWindow root = 0, up = 0, *kids = nullptr;
	unsigned n = 0;
	if (x.QueryTree(g_display, w, &root, &up, &kids, &n) != 0 && kids)
		x.Free(kids);
	if (up != into) x.ReparentWindow(g_display, w, into, 0, 0);
	x.MapWindow(g_display, w);

	int px = 0, py = 0;
	unsigned cw = 0, ch = 0, border = 0, depth = 0;
	if (x.GetGeometry(
			g_display, w, &root, &px, &py, &cw, &ch, &border, &depth) != 0) {
		*width = int(cw);
		*height = int(ch);
	}
	x.Flush(g_display);
}

void resize_child(const Parent&, void* child, int width, int height) {
	if (g_display == nullptr) return;
	x.ResizeWindow(g_display, XWindow(uintptr_t(child)), unsigned(width),
		unsigned(height));
	x.Flush(g_display);
}

std::unique_ptr<Window> create_window(
	const std::string& title, int width, int height, std::string* error) {
	if (!open_display(error)) return nullptr;
	return std::make_unique<X11Window>(title, width, height);
}

bool watch_fd(
	int fd, uint32_t flags, std::function<void(int fd, uint32_t flags)> fn) {
	for (const FdWatch& w : g_fds)
		if (w.fd == fd) return false;
	g_fds.push_back({ fd, flags, std::move(fn) });
	return true;
}

bool modify_fd(int fd, uint32_t flags) {
	for (FdWatch& w : g_fds)
		if (w.fd == fd) {
			w.flags = flags;
			return true;
		}
	return false;
}

bool unwatch_fd(int fd) {
	const size_t n = g_fds.size();
	g_fds.erase(std::remove_if(g_fds.begin(), g_fds.end(),
					[fd](const FdWatch& w) { return w.fd == fd; }),
		g_fds.end());
	return g_fds.size() != n;
}

namespace detail {

void wait_events(int ms) {
	// Events Xlib has already read wouldn't wake the poll
	if (g_display != nullptr) {
		x.Flush(g_display);
		if (x.Pending(g_display) > 0) {
			dispatch_x_events();
			return;
		}
	}

	std::vector<pollfd> fds;
	for (const FdWatch& w : g_fds)
		fds.push_back({ w.fd, poll_events(w.flags), 0 });
	if (g_display != nullptr)
		fds.push_back({ x.ConnectionNumber(g_display), POLLIN, 0 });

	if (::poll(fds.data(), nfds_t(fds.size()), ms) <= 0) return;

	// A callback may watch or unwatch descriptors: each is looked up again
	for (const pollfd& p : fds) {
		if (p.revents == 0) continue;
		auto it = std::find_if(g_fds.begin(), g_fds.end(),
			[&](const FdWatch& w) { return w.fd == p.fd; });
		if (it == g_fds.end()) continue;
		const auto fn = it->fn;
		fn(p.fd, fd_flags(p.revents));
	}

	if (g_display != nullptr) dispatch_x_events();
}

} // namespace detail
} // namespace rv::host::gui

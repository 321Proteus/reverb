/**
 * @file window_win.cpp
 * @brief The editor window and the main thread's loop on Windows
 */
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include "gui.hpp"
#include "loop.hpp"

namespace rv::host::gui {
namespace {

const wchar_t* const kClassName = L"ReverbMinihostEditor";
const DWORD kStyle =
	WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;

#ifndef WM_DPICHANGED
#define WM_DPICHANGED 0x02E0
#endif

template <typename Fn> Fn user32(const char* name) {
	return (Fn)(void*)GetProcAddress(GetModuleHandleW(L"user32.dll"), name);
}

// The DPI of @p hwnd, 96 at 100%
UINT dpi_of(HWND hwnd) {
	using Fn = UINT(WINAPI*)(HWND);
	static const Fn get = user32<Fn>("GetDpiForWindow");
	if (get != nullptr) {
		if (const UINT dpi = get(hwnd)) return dpi;
	}
	HDC dc = GetDC(hwnd);
	const int dpi = GetDeviceCaps(dc, LOGPIXELSX);
	ReleaseDC(hwnd, dc);
	return dpi > 0 ? UINT(dpi) : 96;
}

class Win32Window;

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);

bool register_class() {
	static bool done = false;
	if (done) return true;
	WNDCLASSEXW wc = {};
	wc.cbSize = sizeof(wc);
	wc.lpfnWndProc = wnd_proc;
	wc.hInstance = GetModuleHandleW(nullptr);
	wc.hCursor = LoadCursorW(nullptr, (LPCWSTR)IDC_ARROW);
	wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
	wc.lpszClassName = kClassName;
	done = RegisterClassExW(&wc) != 0;
	return done;
}

std::wstring widen(const std::string& s) {
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
	std::wstring w(n > 0 ? size_t(n) : 1, L'\0');
	if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, &w[0], n);
	return w;
}

/** @brief The outer size of a window of @p style whose client area is
 * @p width x @p height, with the frame of @p dpi (the frame grows with it in
 * a per-monitor aware process)
 */
SIZE outer_size(int width, int height, UINT dpi, DWORD style = kStyle) {
	RECT r = { 0, 0, width, height };
	using Fn = BOOL(WINAPI*)(LPRECT, DWORD, BOOL, DWORD, UINT);
	static const Fn adjust = user32<Fn>("AdjustWindowRectExForDpi");
	if (adjust != nullptr) adjust(&r, style, FALSE, 0, dpi);
	else
		AdjustWindowRectEx(&r, style, FALSE, 0);
	return { r.right - r.left, r.bottom - r.top };
}

class Win32Window final : public Window {
public:
	explicit Win32Window(HWND hwnd) : hwnd_(hwnd) {
		SetWindowLongPtrW(hwnd_, GWLP_USERDATA, (LONG_PTR)this);
	}
	~Win32Window() override {
		SetWindowLongPtrW(hwnd_, GWLP_USERDATA, 0);
		DestroyWindow(hwnd_);
	}

	Parent parent() const override {
		Parent p{ Api::Win32, (void*)hwnd_ };
		p.scale = dpi_of(hwnd_) / 96.0;
		return p;
	}

	void resize(int width, int height) override {
		const SIZE s = outer_size(width, height, dpi_of(hwnd_), style());
		SetWindowPos(hwnd_, nullptr, 0, 0, s.cx, s.cy,
			SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	}

	void set_resizable(bool resizable) override {
		// The client area keeps its size, the frame changes
		RECT client{};
		GetClientRect(hwnd_, &client);
		const DWORD style =
			resizable ? kStyle | WS_THICKFRAME : kStyle & ~WS_THICKFRAME;
		SetWindowLongPtrW(hwnd_, GWL_STYLE, style);
		const SIZE s = outer_size(client.right - client.left,
			client.bottom - client.top, dpi_of(hwnd_), style);
		SetWindowPos(hwnd_, nullptr, 0, 0, s.cx, s.cy,
			SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	}

	void sizing(WPARAM edge, RECT* r) {
		if (!on_resizing) return;

		const SIZE frame = outer_size(0, 0, dpi_of(hwnd_), style());
		int w = (r->right - r->left) - frame.cx;
		int h = (r->bottom - r->top) - frame.cy;
		if (!on_resizing(&w, &h)) {
			RECT now{};
			GetWindowRect(hwnd_, &now);
			*r = now;
			return;
		}

		// The edges the user doesn't hold stay
		const LONG ow = w + frame.cx, oh = h + frame.cy;
		if (edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT ||
			edge == WMSZ_BOTTOMLEFT)
			r->left = r->right - ow;
		else
			r->right = r->left + ow;
		if (edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT)
			r->top = r->bottom - oh;
		else
			r->bottom = r->top + oh;
	}

	void request_close() { close_requested_ = true; }

	void dpi_changed(UINT dpi, const RECT& suggested) {
		SetWindowPos(hwnd_, nullptr, suggested.left, suggested.top,
			suggested.right - suggested.left, suggested.bottom - suggested.top,
			SWP_NOZORDER | SWP_NOACTIVATE);
		if (on_scale_changed) on_scale_changed(dpi / 96.0);
	}

	void show() override {
		ShowWindow(hwnd_, SW_SHOW);
		SetForegroundWindow(hwnd_);
	}

private:
	DWORD style() const { return DWORD(GetWindowLongPtrW(hwnd_, GWL_STYLE)); }

	HWND hwnd_;
};

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	auto* w = (Win32Window*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
	if (msg == WM_CLOSE) {
		// The editor goes first, the owner closes the window after it
		if (w != nullptr) w->request_close();
		return 0;
	}
	if (msg == WM_SIZING && w != nullptr) {
		w->sizing(wp, (RECT*)lp);
		return TRUE;
	}
	if (msg == WM_DPICHANGED && w != nullptr) {
		w->dpi_changed(HIWORD(wp), *(const RECT*)lp);
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

const char* init_process() {
	// Per monitor v2 (W10 1703)
	using CtxFn = BOOL(WINAPI*)(HANDLE);
	if (const CtxFn set = user32<CtxFn>("SetProcessDpiAwarenessContext"))
		if (set((HANDLE)(INT_PTR)-4)) // ..._PER_MONITOR_AWARE_V2
			return "DPI aware per monitor (v2)";

	// W8.1: per monitor, without the child windows' scaling
	if (HMODULE shcore = LoadLibraryW(L"shcore.dll")) {
		using AwareFn = HRESULT(WINAPI*)(int);
		const auto set =
			(AwareFn)(void*)GetProcAddress(shcore, "SetProcessDpiAwareness");
		if (set != nullptr && set(2) == S_OK) // PROCESS_PER_MONITOR_DPI_AWARE
			return "DPI aware per monitor";
	}

	// Vista: the DPI of the system at start
	return SetProcessDPIAware() ? "DPI aware (system)" : nullptr;
}

std::unique_ptr<Window> create_window(
	const std::string& title, int width, int height, std::string* error) {
	if (!register_class()) {
		*error = "RegisterClassEx failed";
		return nullptr;
	}

	const SIZE s = outer_size(width, height, 96);
	HWND hwnd = CreateWindowExW(0, kClassName, widen(title).c_str(), kStyle,
		CW_USEDEFAULT, CW_USEDEFAULT, s.cx, s.cy, nullptr, nullptr,
		GetModuleHandleW(nullptr), nullptr);
	if (hwnd == nullptr) {
		*error =
			"CreateWindowEx failed (" + std::to_string(GetLastError()) + ")";
		return nullptr;
	}
	return std::make_unique<Win32Window>(hwnd);
}

void embed_child(const Parent& parent, void* child, int* width, int* height) {
	HWND hwnd = (HWND)child;
	HWND into = (HWND)parent.handle;
	if (GetParent(hwnd) != into) {
		const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
		SetWindowLongPtrW(hwnd, GWL_STYLE, (style & ~WS_POPUP) | WS_CHILD);
		SetParent(hwnd, into);
		SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
			SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
	}
	ShowWindow(hwnd, SW_SHOWNA);

	RECT r{};
	const bool sized = GetClientRect(hwnd, &r) != 0;
	*width = sized ? int(r.right - r.left) : 0;
	*height = sized ? int(r.bottom - r.top) : 0;
}

void resize_child(const Parent&, void* child, int width, int height) {
	SetWindowPos((HWND)child, nullptr, 0, 0, width, height,
		SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

bool watch_fd(int, uint32_t, std::function<void(int, uint32_t)>) {
	return false;
}
bool modify_fd(int, uint32_t) { return false; }
bool unwatch_fd(int) { return false; }

namespace detail {

void wait_events(int ms) {
	// Also wakes for messages already seen but not yet removed
	MsgWaitForMultipleObjectsEx(
		0, nullptr, DWORD(ms), QS_ALLINPUT, MWMO_INPUTAVAILABLE);

	// The plugin's own windows live on this thread: their messages too
	MSG msg;
	while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
		if (msg.message == WM_QUIT) continue;
		TranslateMessage(&msg);
		DispatchMessageW(&msg);
	}
}

} // namespace detail
} // namespace rv::host::gui

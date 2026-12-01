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
const DWORD kStyle = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU |
					 WS_MINIMIZEBOX | WS_CLIPCHILDREN;

LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
	if (msg == WM_CLOSE) {
		// The editor goes first: the owner closes the window after it
		auto* flag = (bool*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
		if (flag != nullptr) *flag = true;
		return 0;
	}
	return DefWindowProcW(hwnd, msg, wp, lp);
}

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

// The outer size of a window whose client area is @p width x @p height
SIZE outer_size(int width, int height) {
	RECT r = { 0, 0, width, height };
	AdjustWindowRectEx(&r, kStyle, FALSE, 0);
	return { r.right - r.left, r.bottom - r.top };
}

class Win32Window final : public Window {
public:
	explicit Win32Window(HWND hwnd) : hwnd_(hwnd) {
		SetWindowLongPtrW(hwnd_, GWLP_USERDATA, (LONG_PTR)&close_requested_);
	}
	~Win32Window() override { DestroyWindow(hwnd_); }

	Parent parent() const override { return { Api::Win32, (void*)hwnd_ }; }

	void resize(int width, int height) override {
		const SIZE s = outer_size(width, height);
		SetWindowPos(hwnd_, nullptr, 0, 0, s.cx, s.cy,
			SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
	}

	void show() override {
		ShowWindow(hwnd_, SW_SHOW);
		SetForegroundWindow(hwnd_);
	}

private:
	HWND hwnd_;
};

} // namespace

std::unique_ptr<Window> create_window(
	const std::string& title, int width, int height, std::string* error) {
	if (!register_class()) {
		*error = "RegisterClassEx failed";
		return nullptr;
	}

	const SIZE s = outer_size(width, height);
	HWND hwnd = CreateWindowExW(0, kClassName, widen(title).c_str(), kStyle,
		CW_USEDEFAULT, CW_USEDEFAULT, s.cx, s.cy, nullptr, nullptr,
		GetModuleHandleW(nullptr), nullptr);
	if (hwnd == nullptr) {
		*error = "CreateWindowEx failed (" + std::to_string(GetLastError()) +
				 ")";
		return nullptr;
	}
	return std::make_unique<Win32Window>(hwnd);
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

#include "redraw.h"

#include <atomic>

#include "host.h"

namespace f2d::redraw {

namespace {

constexpr wchar_t kClass[] = L"Fluid2DRedraw";
constexpr UINT kAsk = WM_APP;
constexpr UINT kSoon = 30;	 // 頼まれてから描き直すまで（ミリ秒）。今の絵が画面に出るのを待つ
constexpr UINT kLater = 200;  // 編集できないとき（再生中や書き出し中）に、次に見に行くまで

std::atomic<HWND> g_window = nullptr;  // 画面に出ない、知らせを受けるだけの窓

bool redraw() {
	EDIT_HANDLE* const edit = host().edit;
	if (host().edit_state() != EDIT_HANDLE::EDIT_STATE_EDIT || !edit->call_edit_section_param) return false;
	return edit->call_edit_section_param(nullptr, [](void*, EDIT_SECTION* e) { e->set_cursor_layer_frame(e->info->layer, e->info->frame); });
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
	switch (message) {
	case kAsk: SetTimer(window, 1, kSoon, nullptr); return 0;
	case WM_TIMER:
		KillTimer(window, 1);  // 描き直しの中で、また頼まれることがあるので、先に止める
		if (!redraw()) SetTimer(window, 1, kLater, nullptr);
		return 0;
	default: return DefWindowProcW(window, message, wparam, lparam);
	}
}

HINSTANCE this_dll() {
	HMODULE dll = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&window_proc), &dll);
	return dll;
}

} // namespace

void start() {
	if (g_window) return;
	WNDCLASSW c{};
	c.lpfnWndProc = window_proc;
	c.hInstance = this_dll();
	c.lpszClassName = kClass;
	RegisterClassW(&c);
	g_window = CreateWindowExW(0, kClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, c.hInstance, nullptr);
}

void ask() {
	if (const HWND window = g_window) PostMessageW(window, kAsk, 0, 0);
}

void stop() {
	if (const HWND window = g_window.exchange(nullptr)) DestroyWindow(window);
	UnregisterClassW(kClass, this_dll());
}

} // namespace f2d::redraw

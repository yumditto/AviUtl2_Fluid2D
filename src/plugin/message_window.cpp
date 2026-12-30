#include "message_window.h"

namespace f2d {

namespace {

HINSTANCE this_dll() {
	HMODULE dll = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&create_message_window), &dll);
	return dll;
}

} // namespace

HWND create_message_window(const wchar_t* name, WNDPROC proc) {
	WNDCLASSW c{};
	c.lpfnWndProc = proc;
	c.hInstance = this_dll();
	c.lpszClassName = name;
	RegisterClassW(&c);
	return CreateWindowExW(0, name, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, c.hInstance, nullptr);
}

void destroy_message_window(HWND window, const wchar_t* name) {
	if (window) DestroyWindow(window);
	UnregisterClassW(name, this_dll());
}

} // namespace f2d

// 画面に出ない、知らせを受けるだけの窓（メインスレッドの時計に使う）
#pragma once
#include <windows.h>

namespace f2d {

// メインスレッドで呼ぶ。作れなければ nullptr
HWND create_message_window(const wchar_t* name, WNDPROC proc);
void destroy_message_window(HWND window, const wchar_t* name);

} // namespace f2d

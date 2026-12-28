// 本体から受け取ったハンドルと、GPUの入れ物（プロセスで1つ）
#pragma once
#include <mutex>

#include "sdk.h"
#include "sim/device.h"

namespace f2d {

struct Host {
	DWORD version = 0;			   // InitializePlugin が受け取った本体の番号
	EDIT_HANDLE* edit = nullptr;   // RegisterPlugin で受け取る
	CACHE_HANDLE* cache = nullptr;  // InitializeCache で受け取る

	int edit_state() const { return edit && edit->get_edit_state ? edit->get_edit_state() : -1; }
	bool saving() const { return edit_state() == EDIT_HANDLE::EDIT_STATE_SAVE; }
};
Host& host();

// GPUを使う間は mutex を持つ。本体の関数（別のレイヤーを描かせる物など）は、持ったまま呼ばない
struct Gpu {
	std::mutex mutex;
	sim::Device device;
};
Gpu& gpu();

} // namespace f2d

// 本体から受け取ったハンドルと、GPUの入れ物（プロセスで1つ）
#pragma once
#include <mutex>
#include <string>

#include "sdk.h"
#include "sim/device.h"
#include "sim/pool.h"

namespace f2d {

struct Host {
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
	sim::Pool pool;
};
Gpu& gpu();

// オブジェクトの設定の文字列（エイリアス）。読むのに数msかかる（docs/05 の10）ので、個別オブジェクトの2つ目からは、同じ描画の中で読んだ物を返す
std::string object_text(const FILTER_PROC_VIDEO& video, OBJECT_HANDLE object);

} // namespace f2d

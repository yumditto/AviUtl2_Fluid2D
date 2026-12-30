// 「事前計算」：オブジェクトの始まりから終わりまでを、本体に順に描かせて、結果と、別のレイヤーの過去の絵をためる（docs/04）
#pragma once
#include <cstdint>

#include "sdk.h"

namespace f2d::precompute {

void start();  // メインスレッドで、始めに1回
void stop();   // 終わるときに、メインスレッドで

// 「事前計算」のボタン。計算している間にもう一度押すと、やめる
void toggle(EDIT_SECTION& edit, OBJECT_HANDLE object, int64_t effect_id);

struct Status {
	bool running = false;
	int done = 0, total = 0;
	bool asked = false;	 // このフレームは、こちらが頼んで描かれている物か
};
// effect_id の事前計算の様子。frame は、オブジェクトの始まりが0
Status status(int64_t effect_id, int frame);

} // namespace f2d::precompute

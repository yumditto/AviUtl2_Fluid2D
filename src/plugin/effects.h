// 登録する2つの効果
#pragma once
#include "sdk.h"

namespace f2d {

FILTER_PLUGIN_TABLE* fluid_table();		// 流体（メディアオブジェクト）
FILTER_PLUGIN_TABLE* fluidize_table();	// 流体化（フィルタ効果・フィルタオブジェクト）

// エフェクトが残している計算の途中を捨てる。そのIDのエフェクトがないか、まだ描いていなければ false
bool clear_effect(int64_t effect_id);
// そのIDの「流体」か「流体化」があるか
bool has_effect(int64_t effect_id);
void clear_all_effects();

} // namespace f2d

// 登録する2つの効果
#pragma once
#include "sdk.h"

namespace f2d {

FILTER_PLUGIN_TABLE* fluid_table();		// 流体（メディアオブジェクト）
FILTER_PLUGIN_TABLE* fluidize_table();	// 流体化（フィルタ効果・フィルタオブジェクト）

// 「流体」が残している計算の途中を捨てる。そのエフェクトがなければ false
bool clear_fluid(int64_t effect_id);
// そのIDの「流体」があるか
bool is_fluid(int64_t effect_id);
void clear_all_fluids();

} // namespace f2d

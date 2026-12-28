// 登録する2つの効果
#pragma once
#include "sdk.h"

namespace f2d {

FILTER_PLUGIN_TABLE* fluid_table();		// 流体（メディアオブジェクト）
FILTER_PLUGIN_TABLE* fluidize_table();	// 流体化（フィルタ効果・フィルタオブジェクト）

} // namespace f2d

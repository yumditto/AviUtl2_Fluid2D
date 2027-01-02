// プリセット（値は自作）。選んだ物の値を、設定の項目に書き込む
#pragma once
#include <vector>

#include "items.h"

namespace f2d::presets {

// 1つの項目と、書き込む値。選択は選択肢の値、色は 0xRRGGBB
struct Value {
	const ui::ItemInfo* item;
	double value;
};
// 番号 id（「プリセット」の選択肢の値）の物で書き込む、全部の項目。まだ作っていない物は空
// どれか1つのプリセットで変える項目は、ほかのプリセットでは初期値に戻す。続けて選んでも、前の物が残らないように
std::vector<Value> values_of(int id);

// 「適用」を押したとき
void apply(EDIT_SECTION& edit, EFFECT_HANDLE effect);

} // namespace f2d::presets

// プレビュー上のアンカー（ドラッグで、位置と向きを変える）
#pragma once
#include "items.h"
#include "sdk.h"

namespace f2d::anchors {

// 発生源・障害物・力の場の、位置・向き・角度のアンカーと、形の線を置く
// on_screen なら、オブジェクトを動かしても、画面の位置で置く。でなければ、オブジェクトの真ん中から
void place(const FILTER_PROC_VIDEO& video, const ui::EffectItems& items, bool on_screen = false);

} // namespace f2d::anchors

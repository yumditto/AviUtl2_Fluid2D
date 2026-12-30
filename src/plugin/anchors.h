// プレビュー上のアンカー（ドラッグで、位置と向きを変える）
#pragma once
#include "sdk.h"

namespace f2d::anchors {

// 「流体」の発生源の位置・向き・角度のアンカーと、形の線を置く
void place_sources(const FILTER_PROC_VIDEO& video);

} // namespace f2d::anchors

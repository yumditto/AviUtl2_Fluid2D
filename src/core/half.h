// 16bit浮動小数を読み書きする
#pragma once
#include <cstdint>

namespace f2d {

float half_to_float(uint16_t h);
uint16_t float_to_half(float v);  // 0〜1 の値用（1より大きければ1、マイナスやとても小さい値は0にする）

} // namespace f2d

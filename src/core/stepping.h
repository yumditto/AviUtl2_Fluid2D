// 時間の刻み。重さでは変えず、フレームレートと設定だけで決める
#pragma once
#include "core/params.h"

namespace f2d {

struct Stepping {
	int substeps = 1;		 // 1フレームを分ける数
	double dt = 0.0;		 // 1回の時間（秒）
	double frame_time = 0.0;  // 1フレームの時間（秒）
	int preroll = 0;		 // 始まる前に計算するフレームの数
};
Stepping make_stepping(const SimParams& params);

// seconds 秒で100分の1になるとき、time 秒後に残る割合。seconds が0なら減らない
double keep_ratio(double seconds, double time);

} // namespace f2d

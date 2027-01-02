// 時間の刻み。重さでは変えず、フレームレートと設定と、発生源と障害物の動きだけで決める
#pragma once
#include "core/params.h"

namespace f2d {

struct Stepping {
	int substeps = 1;		 // 1フレームを分ける数
	double dt = 0.0;		 // 1回に流れを進める時間（秒）
	double frame_time = 0.0;  // 1フレームの時間（秒）
	double flow_time = 0.0;	 // 1フレームに流れを進める時間（秒）。「速さ」が100%なら frame_time と同じ
	int preroll = 0;		 // 始まる前に計算するフレームの数。「流体化」では、始まりから何フレームか待つなら、マイナス
};
Stepping make_stepping(const SimSetup& setup);
// このフレームの刻み。自動のとき、「速さ」が速いフレームと、発生源や障害物が速く動くフレームを細かくする
Stepping make_stepping(const SimSetup& setup, const FrameParams& frame);

// seconds 秒で100分の1になるとき、time 秒後に残る割合。seconds が0なら減らない
double keep_ratio(double seconds, double time);

} // namespace f2d

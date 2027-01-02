// 計算に効く値の記録。フレームごとに持ち、設定が変わったときに、どのフレームから変わったかを調べる
#pragma once
#include <limits>
#include <vector>

#include "core/params.h"

namespace f2d {

struct Record {
	SimSetup setup;
	// 始まりを0としたフレームごとの値。後ろが同じ値なら短くてよい（最後の値が続く）。空にはしない
	std::vector<FrameParams> frames{ FrameParams{} };

	// 始まる前（マイナス）は、始まりの値
	const FrameParams& at(int frame) const;
	// 前のフレームからのつながり（発生源と障害物の動き、流れの時計、風の変わった分）を入れる
	// 全部のフレームの値を入れてから、shorten の前に呼ぶ
	void link_motion();
	// 後ろの同じ値を省く
	void shorten();

private:
	void link_sheet();
};

// このフレームでは効かない値を、初期値にそろえる（変えても計算し直さないように）。first は、始まりのフレームか
void settle(FrameParams& params, bool first);
// 値がずっと同じでも、フレームごとに計算が変わるか（流れの時計が、始まりからの時間とずれていく）
bool drifts(const FrameParams& params);

constexpr int kNoChange = std::numeric_limits<int>::max();
// 値が違う最初のフレーム。始まる前の計算から違うときは0、同じなら kNoChange
int first_change(const Record& a, const Record& b);

} // namespace f2d

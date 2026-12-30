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
	// 発生源と障害物の、前のフレームからの動きを入れる。全部のフレームの位置を入れてから、shorten の前に呼ぶ
	void link_motion();
	// 後ろの同じ値を省く
	void shorten();
};

constexpr int kNoChange = std::numeric_limits<int>::max();
// 値が違う最初のフレーム。始まる前の計算から違うときは0、同じなら kNoChange
int first_change(const Record& a, const Record& b);

} // namespace f2d

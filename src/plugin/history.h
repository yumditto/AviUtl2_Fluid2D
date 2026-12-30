// 計算に効く設定を、オブジェクトの始まりから終わりまで読む（移動や中間点を付けた項目は、過去のフレームの値が要るため）
#pragma once
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/record.h"
#include "layers.h"
#include "sdk.h"

namespace f2d {

class History {
public:
	// 「流体」の今の設定。前と変わっていなければ、前に読んだ物をそのまま返す（移動がなければ、すぐ終わる）
	// saving なら、升目の大きさは「書き出し」の設定で決める。layers は、先に read しておく
	std::shared_ptr<const Record> read(const FILTER_PROC_VIDEO& video, bool saving, const Layers& layers);

private:
	std::shared_ptr<const Record> add_layers(const Layers& layers, const std::vector<Layers::Use>& uses, int count);

	std::mutex mutex_;
	std::shared_ptr<const Record> record_;	// 「流体」の項目だけの物
	std::string text_;						// 前に読んだときの設定の文字列と、中間点の位置
	std::shared_ptr<const Record> full_, full_from_;  // record_ に、別のレイヤーの位置と絵を足した物と、足す前の物
	long long revision_ = 0;						  // 足したときの Layers::revision
	bool warned_ = false;
};

// 今の設定で、発生源か障害物にするレイヤー
std::vector<Layers::Use> used_layers(const FILTER_PROC_VIDEO& video);

} // namespace f2d

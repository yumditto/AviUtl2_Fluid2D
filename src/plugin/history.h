// 計算に効く設定を、オブジェクトの始まりから終わりまで読む（移動や中間点を付けた項目は、過去のフレームの値が要るため）
#pragma once
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "core/record.h"
#include "sdk.h"

namespace f2d {

class History {
public:
	// 「流体」の今の設定。前と変わっていなければ、前に読んだ物をそのまま返す（移動がなければ、すぐ終わる）
	// saving なら、升目の大きさは「書き出し」の設定で決める
	std::shared_ptr<const Record> read(const FILTER_PROC_VIDEO& video, bool saving);

private:
	std::mutex mutex_;
	std::shared_ptr<const Record> record_;
	std::string text_;	// 前に読んだときの設定の文字列と、中間点の位置
	bool warned_ = false;
};

} // namespace f2d

// 診断：相手の絵を作り直す（#8）。exec_effect に設定の値を渡して、入力とフィルタ効果を順に実行する
#pragma once
#include <array>
#include <string>
#include <vector>

#include "core/alias.h"
#include "sdk.h"

namespace f2d::diag {

// 絵を 16×16 のマスに縮めた物（乗算済み、0〜255）
struct Thumb {
	static constexpr int kSize = 16;
	bool ok = false;
	int width = 0, height = 0;
	std::array<float, kSize * kSize * 4> v{};
};
bool read_thumb(FILTER_PROC_VIDEO* video, LPCWSTR resource, Thumb& out);
bool read_layer_thumb(FILTER_PROC_VIDEO* video, int layer, Thumb& out);	 // "layer:N+"（フィルタ効果まで）
// 明るさの差の最大か、大きさ（px）の差の、大きい方。どちらかがなければ 999
float thumb_distance(const Thumb& a, const Thumb& b);

struct Rebuilt {
	bool input = false;	 // 入力（図形・文字・動画など）を作れた
	int filters = 0, filters_ok = 0;
	double ms = 0.0;
	std::wstring changed;  // 置きかえた項目
	Thumb thumb;
};
// 移動のある項目を、シーンのフレーム scene_frame の値1つに置きかえて作る。force は、入力の項目を決めた値にする
Rebuilt rebuild(FILTER_PROC_VIDEO* video, OBJECT_HANDLE target, const Alias& alias, int scene_frame, const std::vector<AliasItem>& force);

// 相手の設定の文字列をログに出す（ファイルのパスは伏せる）
void log_alias(const Alias& alias);
// 相手の動画ファイルを直接読む時間（#9）。続いたフレームと、離れたフレーム
void check_video_file(const Alias& alias);

} // namespace f2d::diag

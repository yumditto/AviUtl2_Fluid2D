// 別のレイヤーの物の、過去のフレームの絵を、どう得るかを決める（docs/01 の3.6）
#pragma once
#include <string>
#include <vector>

#include "core/alias.h"

namespace f2d {

// エフェクトの種類（本体に聞いた物）
struct EffectKind {
	enum Type { Input, Filter, Output, Other } type = Other;
	bool enabled = true;
};

struct PastPlan {
	enum class How {
		Still,	 // どのフレームも同じ絵
		Remake,	 // そのフレームの設定の値で、作り直す
		Record,	 // 描かれたときの絵を残しておく（作り直せるか分からない物）
	};
	How how = How::Record;
	std::string why;  // Record にした理由
	struct Moving {
		size_t effect, item;  // alias の中の番号
	};
	std::vector<Moving> moving;	 // 移動の付いた項目（出力の項目は除く）
	bool video = false;			 // 入力が動画ファイル
};
// kinds は alias.effects と同じ並び
PastPlan plan_past(const Alias& alias, const std::vector<EffectKind>& kinds);

// 絵の中身に効く設定だけを並べた文字列。位置や拡大率（出力の項目）は入れない
std::string content_text(const Alias& alias, const std::vector<EffectKind>& kinds);

const std::string* find_value(const AliasEffect& effect, std::string_view key);

// 動画ファイルの項目
struct VideoTime {
	double position = 0.0;	// 再生位置（秒）。移動があるなら、そのフレームの値
	double speed = 1.0;		// 再生速度（1 = 100%）。移動があるなら使わない
	bool moves = false;		// 再生位置に移動があるか
	bool loops = false;
};
// 始まりから elapsed 秒たったときに出ている、動画の時刻。total は動画の長さ。出ていなければマイナス
double video_seconds(const VideoTime& v, double elapsed, double total);

} // namespace f2d

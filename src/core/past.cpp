#include "core/past.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iterator>

namespace f2d {

namespace {

// 設定の値だけで絵が決まる（時間では変わらない）とみなす効果。ここにない物は、記録した絵を使う
// 実機で確かめたのは、図形・動画ファイル・ぼかしと、表示速度が0の文字（docs/05 #8）。ほかは、描かれるたびに本物と見比べて、違えば記録に替える
constexpr std::string_view kInputs[] = { "図形", "テキスト", "画像ファイル", "動画ファイル" };
constexpr std::string_view kFilters[] = {
	"ぼかし",	   "境界ぼかし",	 "レンズブラー", "方向ブラー", "放射ブラー", "グロー",	   "発光",	   "閃光",		 "拡散光",	 "縁取り",	 "シャドー",	   "凸エッジ",
	"エッジ抽出", "シャープ",	 "モザイク",	   "色調補正",	 "単色化",	   "グラデーション", "色ずれ", "クロマキー", "カラーキー", "ルミナンスキー", "クリッピング", "斜めクリッピング",
	"領域拡張",	   "リサイズ",	 "ローテーション", "反転",	   "ミラー",	   "極座標変換",
};

template <size_t N>
bool any_of(const std::string_view (&list)[N], std::string_view name) {
	return std::find(std::begin(list), std::end(list), name) != std::end(list);
}

// 「100.00,300.00,直線移動,0」のように、数と「,」で始まるか
bool looks_moving(const std::string& v) {
	const char* const begin = v.c_str();
	char* end = nullptr;
	std::strtod(begin, &end);
	return end != begin && *end == ',';
}

bool is_zero(const std::string& v) { return !looks_moving(v) && std::atof(v.c_str()) == 0.0; }

} // namespace

const std::string* find_value(const AliasEffect& effect, std::string_view key) {
	for (const auto& i : effect.items)
		if (i.key == key) return &i.value;
	return nullptr;
}

PastPlan plan_past(const Alias& alias, const std::vector<EffectKind>& kinds) {
	PastPlan plan;
	const auto record = [&](std::string why) {
		plan = {};
		plan.why = std::move(why);
		return plan;
	};
	if (alias.effects.empty() || kinds.size() != alias.effects.size()) return record("設定を読めない");
	bool input = false;
	for (size_t e = 0; e < alias.effects.size(); e++) {
		const AliasEffect& effect = alias.effects[e];
		const EffectKind& kind = kinds[e];
		if (kind.type == EffectKind::Output || (kind.type == EffectKind::Filter && !kind.enabled)) continue;
		const bool known = kind.type == EffectKind::Input ? !input && any_of(kInputs, effect.name) : kind.type == EffectKind::Filter && input && any_of(kFilters, effect.name);
		if (!known) return record("「" + effect.name + "」がある");
		if (kind.type == EffectKind::Input) {
			input = true;
			plan.video = effect.name == "動画ファイル";
		}
		if (effect.name == "テキスト") {
			// 1文字ずつ出る文字や、時刻などを書いた文字は、時間で変わる
			const std::string *speed = find_value(effect, "表示速度"), *text = find_value(effect, "テキスト"), *scroll = find_value(effect, "自動スクロール");
			if (!speed || !is_zero(*speed)) return record("文字の「表示速度」が0でない");
			if (text && text->find("<?") != std::string::npos) return record("文字の中にスクリプトがある");
			if (scroll && !is_zero(*scroll)) return record("文字の「自動スクロール」がある");
		}
		for (size_t i = 0; i < effect.items.size(); i++) {
			const AliasItem& item = effect.items[i];
			if (item.key == "テキスト" || item.key == "ファイル" || item.key == "フォント" || !looks_moving(item.value)) continue;
			if (plan.video && item.key == "再生速度") return record("動画の「再生速度」に移動がある");
			plan.moving.push_back({ e, i });
		}
	}
	if (!input) return record("入力がない");
	plan.how = plan.video || !plan.moving.empty() ? PastPlan::How::Remake : PastPlan::How::Still;
	return plan;
}

std::string content_text(const Alias& alias, const std::vector<EffectKind>& kinds) {
	std::string out;
	for (size_t e = 0; e < alias.effects.size(); e++) {
		const EffectKind kind = e < kinds.size() ? kinds[e] : EffectKind{};
		if (kind.type == EffectKind::Output || (kind.type == EffectKind::Filter && !kind.enabled)) continue;
		out += "[" + alias.effects[e].name + "]\n";
		for (const auto& i : alias.effects[e].items) out += i.key + "=" + i.value + "\n";
	}
	return out;
}

double video_seconds(const VideoTime& v, double elapsed, double total) {
	double t = v.moves ? v.position : v.position + elapsed * v.speed;
	if (total <= 0.0) return -1.0;
	if (v.loops) t -= std::floor(t / total) * total;
	return t < total ? t : -1.0;
}

} // namespace f2d

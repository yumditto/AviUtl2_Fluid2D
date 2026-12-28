// オブジェクトエイリアス（EDIT_SECTION::get_object_alias が返す UTF-8 の文字列）を読む
// 形は SDK に「オブジェクトエイリアスファイル(.object)と同じ」「effect.name」とだけ書かれている。
// そのため決めつけずに、[見出し] と「名前=値」の並びとして読む
#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace f2d {

struct AliasItem {
	std::string key, value;
};

// effect.name のある見出し1つ分
struct AliasEffect {
	std::string section;  // [ ] の中
	std::string name;	  // effect.name の値
	std::vector<AliasItem> items;	// effect. で始まる物を除いた設定
};

struct Alias {
	std::vector<AliasItem> head;	  // effect.name のない見出しの中（オブジェクトの長さなど）
	std::vector<AliasEffect> effects;  // 並び順のまま
};

Alias parse_alias(std::string_view text);

// ファイルのパスに見える値か（ログに出さないため。例：C:\…、\\server\…）
bool looks_like_path(std::string_view value);
// ログに出す形。パスは「(ファイル).mp4」のように拡張子だけにし、長い値は切る
std::string value_for_log(std::string_view value, size_t max_bytes = 60);

// 数値を設定値の文字列にする。小数の桁は、今の値（like）の最初の数字に合わせる（なければ2桁）
std::string number_like(double value, std::string_view like);

// 設定の中身が変わったかを見るための値（FNV-1a）
unsigned long long hash_text(std::string_view text);

} // namespace f2d

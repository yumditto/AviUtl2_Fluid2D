#include "presets.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <string>

#include "log.h"

namespace f2d::presets {

namespace {

// 初期値から変える所だけを書く
struct Change {
	const void* item;
	double value;
};
struct Preset {
	int id;
	std::vector<Change> changes;
};

// 「煙」は、全部が初期値
const std::vector<Preset>& presets() {
	static const std::vector<Preset> all = [] {
		const auto& ui = ui::fluid();
		const auto &a = ui.source[0], &b = ui.source[1];
		return std::vector<Preset>{
			{ ui::kPresetSmoke, {} },
			// 細い煙がまっすぐ立ちのぼり、上のほうで渦を巻く。粘りがないと、すぐ下からくずれる
			{ ui::kPresetIncense,
			  { { ui.buoyancy, 400 }, { ui.swirl, 0 }, { ui.turbulence, 8 }, { ui.fade, 6 }, { ui.density, 150 }, { ui.preroll, 2 }, { ui.viscosity, 20 }, { ui.turb_size, 400 }, { ui.turb_detail, 1 }, { ui.softness, 60 },
				{ a.size, 14 }, { a.blur, 6 }, { a.noise, 0 }, { a.speed, 220 } } },
			// 上から落としたインクが、沈みながら広がる
			{ ui::kPresetInk,
			  { { ui.kind, ui::kInk }, { ui.buoyancy, 0 }, { ui.swirl, 30 }, { ui.turbulence, 10 }, { ui.fade, 0 }, { ui.density, 150 }, { ui.weight, 70 }, { ui.bleed, 0 }, { ui.pool, 0 },
				{ a.y, -300 }, { a.size, 60 }, { a.blur, 10 }, { a.noise, 10 }, { a.heat, 0 }, { a.speed, 150 }, { a.direction, 90 }, { a.color, 0x2050d0 } } },
			// 青と黄が左右からぶつかり、混ざった所が緑になる
			{ ui::kPresetPaint,
			  { { ui.kind, ui::kPaint }, { ui.source_count, 2 }, { ui.buoyancy, 0 }, { ui.swirl, 30 }, { ui.fade, 0 }, { ui.density, 200 }, { ui.bleed, 10 }, { ui.pool, 30 },
				{ a.x, -350 }, { a.y, 50 }, { a.size, 130 }, { a.heat, 0 }, { a.speed, 420 }, { a.direction, -10 }, { a.color, 0x2060ff },
				{ b.x, 350 }, { b.y, -50 }, { b.size, 130 }, { b.heat, 0 }, { b.speed, 420 }, { b.direction, 170 }, { b.color, 0xffd020 } } },
		};
	}();
	return all;
}

const Preset* find(int id) {
	const auto& all = presets();
	const auto i = std::find_if(all.begin(), all.end(), [&](const Preset& p) { return p.id == id; });
	return i == all.end() ? nullptr : &*i;
}

// 保存される値の文字列は「エイリアスファイルの設定値と同じ」とだけヘッダーにある。今の値を読み、その形に合わせて書く
class Writer {
public:
	Writer(EDIT_SECTION& edit, EFFECT_HANDLE effect) : edit_(edit), effect_(effect) {}

	void put(const ui::ItemInfo& item, double value) {
		const char* const read = edit_.get_effect_item_value(effect_, item.name);
		const std::string now = read ? read : "";
		std::string text;
		switch (item.type) {
		case ui::ItemInfo::kTrack:
			// 中間点や移動のある項目（「,」が入る）に数を1つ書くと、本体が落ちる（AutoFill の実機）。書かずに残す
			if (now.find(',') != std::string::npos) {
				moving += (moving.empty() ? L"" : L"、") + std::wstring(item.name);
				return;
			}
			text = number(now, value);
			break;
		case ui::ItemInfo::kCheck: text = value != 0.0 ? "1" : "0"; break;
		case ui::ItemInfo::kSelect: text = choice(now, *static_cast<const FILTER_ITEM_SELECT*>(item.item), static_cast<int>(value)); break;
		case ui::ItemInfo::kColor: text = color(now, static_cast<unsigned>(value)); break;
		default: break;
		}
		if (text == now && !now.empty()) return;
		if (now.empty() || text.empty() || !edit_.set_effect_item_value(effect_, item.name, text.c_str())) {
			failed++;
			log::warn(L"プリセット：「%ls」に書けない（今の値「%hs」、書く値「%hs」）", item.name, now.c_str(), text.c_str());
			return;
		}
		written++;
	}

	// 選択の、今の値。ボタンを押したときの item.value は、最後に描いた物の値なので使わない
	int chosen(const FILTER_ITEM_SELECT& item) const {
		const char* const read = edit_.get_effect_item_value(effect_, item.name);
		const std::string now = read ? read : "";
		if (all_of(now, std::isdigit)) return std::atoi(now.c_str());
		for (const auto* i = item.list; i->name; i++)
			if (utf8(i->name) == now) return i->value;
		log::warn(L"「%ls」の値が読めない（「%hs」）", item.name, now.c_str());
		return item.value;
	}

	int written = 0, failed = 0;
	std::wstring moving;  // 中間点や移動があって、書かなかった項目

private:
	static bool all_of(const std::string& s, int (*kind)(int)) {
		return !s.empty() && std::all_of(s.begin(), s.end(), [&](char c) { return kind(static_cast<unsigned char>(c)) != 0; });
	}
	static std::string number(const std::string& now, double value) {
		const size_t dot = now.find('.');
		char text[64];
		std::snprintf(text, sizeof(text), "%.*f", dot == std::string::npos ? 0 : static_cast<int>(std::min<size_t>(now.size() - dot - 1, 6)), value);
		return text;
	}
	// 選択肢の値か、名前のどちらかで保存されている
	static std::string choice(const std::string& now, const FILTER_ITEM_SELECT& item, int value) {
		if (all_of(now, std::isdigit)) return std::to_string(value);
		for (const auto* i = item.list; i->name; i++)
			if (i->value == value) return utf8(i->name);
		return "";
	}
	// 16進6桁のときだけ書く
	static std::string color(const std::string& now, unsigned value) {
		if (now.size() != 6 || !all_of(now, std::isxdigit)) return "";
		char text[16];
		std::snprintf(text, sizeof(text), "%06x", value & 0xffffffu);
		return text;
	}
	static std::string utf8(const wchar_t* w) {
		std::string out;
		for (; *w; w++) {
			const unsigned c = static_cast<unsigned>(*w);  // 選択肢の名前は BMP の文字だけ
			if (c >= 0x800) out += static_cast<char>(0xe0 | (c >> 12)), out += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
			else if (c >= 0x80) out += static_cast<char>(0xc0 | (c >> 6));
			out += static_cast<char>(c < 0x80 ? c : 0x80 | (c & 0x3f));
		}
		return out;
	}

	EDIT_SECTION& edit_;
	EFFECT_HANDLE effect_;
};

} // namespace

std::vector<Value> values_of(int id) {
	std::vector<Value> out;
	const Preset* const chosen = find(id);
	if (!chosen) return out;
	for (const auto& info : ui::fluid_set().infos) {
		const auto changes = [&](const Preset& p) { return std::find_if(p.changes.begin(), p.changes.end(), [&](const Change& c) { return c.item == info.item; }); };
		if (std::none_of(presets().begin(), presets().end(), [&](const Preset& p) { return changes(p) != p.changes.end(); })) continue;
		const auto mine = changes(*chosen);
		out.push_back({ &info, mine == chosen->changes.end() ? info.initial : mine->value });
	}
	return out;
}

void apply(EDIT_SECTION& edit, EFFECT_HANDLE effect) {
	Writer writer(edit, effect);
	const FILTER_ITEM_SELECT& select = *ui::fluid().preset;
	const int id = writer.chosen(select);
	LPCWSTR name = L"";
	for (const auto* i = select.list; i->name; i++)
		if (i->value == id) name = i->name;
	const auto values = values_of(id);
	if (values.empty()) {
		log::info(L"プリセット「%ls」は、まだ作っていません", name);
		return;
	}
	for (const Value& v : values) writer.put(*v.item, v.value);
	log::info(L"プリセット「%ls」を適用した：変えた項目 %d、変えられなかった項目 %d%ls%ls", name, writer.written, writer.failed, writer.moving.empty() ? L"" : L"。中間点があるので変えなかった項目：", writer.moving.c_str());
}

} // namespace f2d::presets

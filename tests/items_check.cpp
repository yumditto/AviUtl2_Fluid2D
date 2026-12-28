// 設定項目の定義の検査。--dump を付けると、check_items_doc.py が読む表を出す
#include <cstdio>
#include <cwchar>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "items.h"

#if F2D_DIAG
#include "diag_buttons.h"
// ボタンの中身は見ないので、空にしておく
namespace f2d::diag {
void on_run_button(EDIT_SECTION*, OBJECT_HANDLE, LPCWSTR, LPCWSTR) {}
void on_render_order_button(EDIT_SECTION*, OBJECT_HANDLE, LPCWSTR, LPCWSTR) {}
void on_redraw_button(EDIT_SECTION*, OBJECT_HANDLE, LPCWSTR, LPCWSTR) {}
} // namespace f2d::diag
#endif

namespace {

using f2d::ui::ItemSet;
using f2d::ui::Use;
using Op = FILTER_ITEM_HIDE_RULE::OPERATOR;

int g_errors = 0;

std::string utf8(const wchar_t* w) {
	std::string out;
	for (; *w; w++) {
		const unsigned c = static_cast<unsigned>(*w);  // 項目の名前は BMP の文字だけ
		if (c < 0x80) {
			out += static_cast<char>(c);
		} else if (c < 0x800) {
			out += static_cast<char>(0xc0 | (c >> 6));
			out += static_cast<char>(0x80 | (c & 0x3f));
		} else {
			out += static_cast<char>(0xe0 | (c >> 12));
			out += static_cast<char>(0x80 | ((c >> 6) & 0x3f));
			out += static_cast<char>(0x80 | (c & 0x3f));
		}
	}
	return out;
}

void fail(const std::string& text) {
	std::fprintf(stderr, "NG: %s\n", text.c_str());
	g_errors++;
}

// どの項目も、最初の2つが種別と設定名（非表示ルールも同じ）
struct Head {
	LPCWSTR type, name;
};

struct Row {
	std::string type, name;
	const void* item;
};

std::string number(double v) {
	char b[64];
	std::snprintf(b, sizeof(b), "%g", v);
	return b;
}

struct Checker {
	const char* effect;
	const ItemSet& set;
	std::vector<Row> rows;
	std::map<std::string, std::vector<const FILTER_ITEM_HIDE_RULE*>> rules;

	Checker(const char* e, const ItemSet& s) : effect(e), set(s) {
		std::set<std::string> names, groups;
		std::map<std::string, const void*> conditions;
		int n = 0;
		for (void** p = set.list; *p; p++, n++) {
			const auto* head = static_cast<const Head*>(*p);
			const std::string type = utf8(head->type);
			if (type == "hiderule") {
				const auto* r = static_cast<const FILTER_ITEM_HIDE_RULE*>(*p);
				rules[utf8(r->name)].push_back(r);
				continue;
			}
			const std::string name = utf8(head->name);
			if (!rules.empty()) fail("非表示ルールは最後に並べる：" + name);
			if (type == "group") groups.insert(name);
			else if (!names.insert(name).second) fail("名前が重なっている：" + name);
			if (type == "check" || type == "select") conditions[name] = *p;
			if (type == "track2") check_track(name, static_cast<const FILTER_ITEM_TRACK*>(*p));
			if (type == "select") check_select(name, static_cast<const FILTER_ITEM_SELECT*>(*p));
			rows.push_back({ type, name, *p });
		}
		if (n != set.count) fail("項目の数が合わない");
		for (const auto& [target, list] : rules) {
			if (groups.count(target)) fail("グループは隠さない（中の項目が残るため）：" + target);
			if (!names.count(target)) fail("非表示ルールの対象がない：" + target);
			for (const auto* r : list)
				if (!conditions.count(utf8(r->condition_name))) fail("非表示ルールの条件が選択かチェックでない：" + target + " ← " + utf8(r->condition_name));
		}
		std::printf("%s：%d 個（値を持つ項目 %d、非表示ルールのある項目 %d）\n", effect, set.count, static_cast<int>(set.infos.size()), static_cast<int>(rules.size()));
	}

	void check_track(const std::string& name, const FILTER_ITEM_TRACK* t) {
		if (t->s >= t->e || t->value < t->s || t->value > t->e || t->step <= 0) fail("範囲か初期値がおかしい：" + name);
	}
	void check_select(const std::string& name, const FILTER_ITEM_SELECT* s) {
		std::set<int> values;
		for (const auto* i = s->list; i->name; i++)
			if (!values.insert(i->value).second) fail("選択肢の値が重なっている：" + name);
		if (!values.count(s->value)) fail("初期値が選択肢にない：" + name);
	}

	static bool hidden(const FILTER_ITEM_HIDE_RULE* r, int value) {
		switch (r->condition_operator) {
		case Op::EQUAL: return value == r->condition_value;
		case Op::NOT_EQUAL: return value != r->condition_value;
		case Op::GREATER: return value > r->condition_value;
		case Op::LESS: return value < r->condition_value;
		}
		return false;
	}
	// 「条件の項目:出るときの選択肢|…」を ; でつなぐ
	std::string conditions(const std::string& name) const {
		const auto found = rules.find(name);
		if (found == rules.end()) return {};
		std::map<std::string, std::vector<const FILTER_ITEM_HIDE_RULE*>> by_condition;
		for (const auto* r : found->second) by_condition[utf8(r->condition_name)].push_back(r);
		std::string out;
		for (const auto& [condition, list] : by_condition) {
			std::string shown;
			auto test = [&, &list = list](const std::string& label, int value) {
				for (const auto* r : list)
					if (hidden(r, value)) return;
				shown += (shown.empty() ? "" : "|") + label;
			};
			for (const auto& row : rows) {
				if (row.name != condition) continue;
				if (row.type == "check") {
					test("オフ", 0);
					test("オン", 1);
				} else if (row.type == "select") {
					for (const auto* i = static_cast<const FILTER_ITEM_SELECT*>(row.item)->list; i->name; i++) test(utf8(i->name), i->value);
				}
			}
			out += (out.empty() ? "" : ";") + condition + ":" + shown;
		}
		return out;
	}

	// 効果 種別 名前 効く所 初期値 最小 最大 刻み 0の表示 選択肢 出る条件
	void dump() const {
		std::map<const void*, Use> uses;
		for (const auto& i : set.infos) uses[i.item] = i.use;
		for (const auto& row : rows) {
			std::string value, range = "\t\t\t", options;
			if (row.type == "track2") {
				const auto* t = static_cast<const FILTER_ITEM_TRACK*>(row.item);
				value = number(t->value);
				range = number(t->s) + "\t" + number(t->e) + "\t" + number(t->step) + "\t" + (t->zero_display ? utf8(t->zero_display) : "");
			} else if (row.type == "select") {
				const auto* s = static_cast<const FILTER_ITEM_SELECT*>(row.item);
				for (const auto* i = s->list; i->name; i++) {
					options += (options.empty() ? "" : "|") + utf8(i->name);
					if (i->value == s->value) value = utf8(i->name);
				}
			} else if (row.type == "check") {
				value = static_cast<const FILTER_ITEM_CHECK*>(row.item)->value ? "オン" : "オフ";
			} else if (row.type == "color2") {
				const auto c = static_cast<const FILTER_ITEM_COLOR*>(row.item)->value.get_color();
				value = hex(c.r, c.g, c.b);
			} else if (row.type == "colorlist") {
				const auto* c = static_cast<const FILTER_ITEM_COLOR_LIST<f2d::ui::kGradientColors>*>(row.item);
				for (int i = 0; i < c->num; i++) value += (i ? "|" : "") + hex(c->value[i].color.r, c->value[i].color.g, c->value[i].color.b);
			}
			const auto use = uses.find(row.item);
			const char* use_text = use == uses.end() ? "" : use->second == Use::Sim ? "計算" : use->second == Use::Look ? "見た目" : "なし";
			std::printf("%s\t%s\t%s\t%s\t%s\t%s\t%s\t%s\n", effect, row.type.c_str(), row.name.c_str(), use_text, value.c_str(), range.c_str(), options.c_str(),
						conditions(row.name).c_str());
		}
	}
	static std::string hex(int r, int g, int b) {
		char text[16];
		std::snprintf(text, sizeof(text), "%02x%02x%02x", r, g, b);
		return text;
	}
};

} // namespace

int main(int argc, char** argv) {
	const Checker fluid("流体", f2d::ui::fluid_set()), fluidize("流体化", f2d::ui::fluidize_set());
	if (argc > 1 && std::string(argv[1]) == "--dump") {
		fluid.dump();
		fluidize.dump();
	}
	std::fprintf(stderr, "%s（%d 件の問題）\n", g_errors == 0 ? "OK" : "NG", g_errors);
	return g_errors == 0 ? 0 : 1;
}

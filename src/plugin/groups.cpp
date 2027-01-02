#include "groups.h"

#include <algorithm>
#include <cstdlib>
#include <utility>

#include "core/alias.h"
#include "host.h"
#include "log.h"
#include "text.h"

namespace f2d {

namespace {

constexpr LPCWSTR kName = L"グループ制御";
// 項目の名前は、実機ではまだ確かめていない（docs/05 #20）。「標準描画」と同じとみなし、なければログに出す
constexpr const char* kItems[] = { "X", "Y", "Z軸回転", "拡大率" };

// 「0.00」「0.00,30.00,直線移動,0」のような値の、始めに並ぶ数に、0でない物があるか
bool is_used(const std::string& value) {
	for (const char* p = value.c_str();;) {
		char* end = nullptr;
		const double v = std::strtod(p, &end);
		if (end == p || v != 0.0 || *end != ',') return end != p && v != 0.0;
		p = end + 1;
	}
}

} // namespace

// 同じことは、1回だけログに出す
void Groups::warn(bool& told, const std::wstring& text) {
	if (!told) log::warn(L"%ls", text.c_str());
	told = true;
}

// object がグループ制御なら、設定を読む
bool Groups::read_group(const FILTER_PROC_VIDEO& video, OBJECT_HANDLE object, Group& out) {
	const EDIT_SECTION& edit = *video.edit;
	if (edit.count_object_effect(object, kName) <= 0) return false;
	std::string flags;
	for (int i = 0; const EFFECT_HANDLE effect = edit.get_effect_handle(object, i); i++) {
		const bool on = edit.get_effect_enable(effect);
		flags += on ? "1" : "0";
		if (!out.effect && narrow(edit.get_effect_name(effect)) == narrow(kName)) {
			out.effect = effect;
			out.enabled = on;
		} else if (on) {
			warn(told_effects_, L"グループ制御に足した効果は見ないので、別のレイヤーの位置や形がずれることがあります");
		}
	}
	if (!out.effect) return false;
	out.joins = edit.get_object_flag(object, OBJECT_FLAG_TYPE::ENABLE_GROUP);
	out.text = object_text(video, object);
	const Alias alias = parse_alias(out.text);
	out.text += flags + (out.joins ? "+" : "-");
	for (int i = 0; i < edit.get_object_section_num(object); i++) out.text += "|" + std::to_string(edit.get_object_section_frame(object, i) - origin_);

	const auto found = std::find_if(alias.effects.begin(), alias.effects.end(), [](const AliasEffect& e) { return e.name == narrow(kName); });
	const std::vector<AliasItem> none;
	const auto& items = found == alias.effects.end() ? none : found->items;
	const auto range = std::find_if(items.begin(), items.end(), [](const AliasItem& i) { return i.key.starts_with("対象レイヤー"); });
	bool known = range != items.end();
	if (known) out.reach = std::max(std::atoi(range->value.c_str()), 0);
	std::string names;
	for (const auto& i : items) names += (names.empty() ? "" : "、") + i.key;
	for (const char* const name : kItems) known = known && std::any_of(items.begin(), items.end(), [&](const AliasItem& i) { return i.key == name; });
	if (!known) warn(told_items_, L"グループ制御の項目の名前が思っていた物と違うので、別のレイヤーの位置がずれることがあります（項目：" + widen(names) + L"）");
	const auto used = [&](const char* name) { return std::any_of(items.begin(), items.end(), [&](const AliasItem& i) { return i.key == name && is_used(i.value); }); };
	if (used("Z") || used("X軸回転") || used("Y軸回転") || used("縦横比")) warn(told_depth_, L"グループ制御のX軸・Y軸の回転と、Z・縦横比は見ないので、別のレイヤーの位置がずれます");
	return true;
}

// レイヤーの上のグループ制御を、groups_ に足す
void Groups::scan(const FILTER_PROC_VIDEO& video, int layer) {
	const EDIT_SECTION& edit = *video.edit;
	if (!edit.get_layer_enable(layer)) return;
	for (int frame = 0; frame < count_;) {
		const OBJECT_HANDLE object = edit.find_object(layer, origin_ + frame);
		if (!object) return;
		const OBJECT_LAYER_FRAME at = edit.get_object_layer_frame(object);
		Group g;
		g.layer = layer;
		g.start = at.start - origin_;
		g.end = at.end - origin_;
		if (g.end < frame || g.start >= count_) return;
		frame = g.end + 1;
		if (read_group(video, object, g)) groups_.push_back(std::move(g));
	}
}

void Groups::read(const FILTER_PROC_VIDEO& video, int layers, bool all) {
	const EDIT_SECTION& edit = *video.edit;
	const OBJECT_INFO& o = *video.object;
	const int count = std::max(o.frame_e - o.frame_s + 1, 1);
	layers = std::max(layers, o.effect_layer);
	// 再生中や書き出し中は変わらないので、少しずつでよい
	all = all || !version_ || layers != layers_ || o.frame_s != origin_ || count != count_ || host().edit_state() == EDIT_HANDLE::EDIT_STATE_EDIT;
	layers_ = layers;
	origin_ = o.frame_s;
	count_ = count;
	own_layer_ = o.effect_layer;
	own_joins_ = edit.get_object_flag(o.handle, OBJECT_FLAG_TYPE::ENABLE_GROUP);
	next_ = (next_ + 1) % std::max(layers, 1);
	const std::vector<Group> before = std::exchange(groups_, {});
	for (int layer = 0; layer < layers; layer++)
		if (all || layer == next_ || std::any_of(before.begin(), before.end(), [&](const Group& g) { return g.layer == layer; })) scan(video, layer);

	const auto same_place = [](const Group& a, const Group& b) { return a.layer == b.layer && a.start == b.start && a.end == b.end && a.reach == b.reach; };
	if (!std::equal(groups_.begin(), groups_.end(), before.begin(), before.end(), same_place))
		for (const Group& g : groups_) log::info(L"グループ制御を見つけた：レイヤー%d、%d〜%d フレーム目、対象レイヤー数 %d", g.layer + 1, g.start, g.end, g.reach);
	std::string text = std::to_string(own_layer_) + (own_joins_ ? "+" : "-") + std::to_string(origin_);
	for (const Group& g : groups_) text += "\n" + std::to_string(g.layer) + "," + std::to_string(g.start) + "," + std::to_string(g.end) + "\n" + g.text;
	if (text != text_ || !version_) version_++;
	text_ = std::move(text);
	if (o.is_group_target() == above(own_layer_, own_joins_, o.frame).empty())
		warn(told_own_, L"「流体」にかかるグループ制御を正しく見つけられないので、別のレイヤーの位置がずれることがあります");
}

// layer の物を動かすグループ制御。近い順
std::vector<const Groups::Group*> Groups::above(int layer, bool joins, int frame) const {
	std::vector<const Group*> out;
	while (joins) {
		const auto near_one = std::find_if(groups_.rbegin(), groups_.rend(), [&](const Group& g) { return g.enabled && g.layer < layer && frame >= g.start && frame <= g.end && (!g.reach || g.layer + g.reach >= layer); });
		if (near_one == groups_.rend()) break;
		out.push_back(&*near_one);
		// グループ制御も、その上のグループ制御で動く
		layer = near_one->layer;
		joins = near_one->joins;
	}
	return out;
}

Placement Groups::read_pose(const EDIT_SECTION& edit, const Group& group, int frame) const {
	const auto value = [&](LPCWSTR name, double usual) {
		double v = usual;
		return edit.get_effect_track_value(group.effect, name, origin_ + frame, &v) ? v : usual;
	};
	const Placement move{ value(L"X", 0.0), value(L"Y", 0.0), value(L"拡大率", 100.0) / 100.0, value(L"Z軸回転", 0.0) };
	return move * Placement{ -value(L"中心X", 0.0), -value(L"中心Y", 0.0) };
}

Placement Groups::at(const EDIT_SECTION& edit, int layer, bool joins, int frame) const {
	auto list = above(layer, joins, frame), own = above(own_layer_, own_joins_, frame);
	while (!list.empty() && !own.empty() && list.back() == own.back()) {
		list.pop_back();
		own.pop_back();
	}
	const auto all = [&](const std::vector<const Group*>& groups) {
		Placement p;
		for (const Group* g : groups) p = read_pose(edit, *g, frame) * p;
		return p;
	};
	if (own.empty()) return all(list);
	return all(own).inverse() * all(list);
}

} // namespace f2d

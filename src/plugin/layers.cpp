#include "layers.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iterator>
#include <limits>
#include <mutex>
#include <utility>

#include "host.h"
#include "log.h"
#include "text.h"

namespace f2d {

namespace {

constexpr LPCWSTR kReal = L"resource:f2d_layer", kRemade = L"resource:f2d_remade";
constexpr double kRecordPixel = 2.0;  // 記録する絵の、1画素の大きさ（画面の px）
// 動画の時刻に足す長さ。どのコマになるかの丸め方が分からないので、前から順に試し、本物と違ったら次にする（docs/05 #8）
struct Shift {
	double video, frame;  // 動画の1コマと、シーンのフレームか動画のコマの短いほうに対する割合
};
constexpr Shift kShifts[] = { { 0.0, 0.25 }, { 0.5, 0.25 }, { 0.0, -0.25 } };	 // 切り捨て、四捨五入、切り捨てで1つ前になる物

// レイヤーを使う発生源か障害物を渡して、f を呼ぶ
template <typename Frame, typename F>
auto with(Frame& frame, const Layers::Use& use, F f) {
	const size_t k = static_cast<size_t>(use.index);
	return use.obstacle ? f(frame.obstacles[k]) : f(frame.sources[k]);
}

// 番号を混ぜる。0にはならない
uint64_t mix(uint64_t h, uint64_t v) {
	h = (h ^ v) * 0x9e3779b97f4a7c15ull;
	h ^= h >> 29;
	return h ? h : 1;
}

// 写した絵ごとの番号。同じ物でも、本物を写すか作り直すかで色の丸めが少し違うので、写し直したら別の絵とみなす
uint64_t next_copy() {
	static std::atomic<uint64_t> last = 0;
	return ++last;
}

} // namespace

std::vector<EffectKind> read_kinds(EDIT_SECTION& edit, OBJECT_HANDLE object, const Alias& alias) {
	std::vector<EffectKind> kinds;
	for (size_t i = 0; i < alias.effects.size(); i++) {
		const EFFECT_HANDLE effect = edit.get_effect_handle(object, static_cast<int>(i));
		int type = 0, flag = 0;
		if (!effect || narrow(edit.get_effect_name(effect)) != alias.effects[i].name || !edit.get_effect_type_flag(effect, &type, &flag)) return {};
		EffectKind kind;
		const bool input = type == EDIT_HANDLE::EFFECT_TYPE_INPUT, filter = type == EDIT_HANDLE::EFFECT_TYPE_FILTER;
		if (type == EDIT_HANDLE::EFFECT_TYPE_OUTPUT || ((input || filter) && !(flag & EDIT_HANDLE::EFFECT_FLAG_VIDEO))) kind.type = EffectKind::Output;  // 音だけの物も、絵には効かない
		else if (input) kind.type = EffectKind::Input;
		else if (filter) kind.type = EffectKind::Filter;
		kind.enabled = edit.get_effect_enable(effect);
		kinds.push_back(kind);
	}
	return kinds;
}

double Layers::Body::shrink(int frame, const Use& use) const {
	const Pose& pose = poses[static_cast<size_t>(std::clamp(frame - first, 0, static_cast<int>(poses.size()) - 1))];
	const double scale = std::max({ std::abs(pose.scale_x), std::abs(pose.scale_y), 0.01f });
	if (plan.how == PastPlan::How::Record) return kRecordPixel / scale;	 // あとで「ぼかし」を弱めても使えるように、use.fine は見ない
	return std::exp2(std::floor(std::max(std::log2(use.fine / scale), 0.0)));  // 大きさが少し変わるたびに作り直さないように、2倍ずつ変える
}

uint64_t Layers::Body::picture(int frame, const Use& use) const {
	uint64_t base = mix(key, static_cast<uint64_t>(use.channel) + 1);
	if (plan.how != PastPlan::How::Record) base = mix(base, static_cast<uint64_t>(shrink(frame, use)));
	switch (plan.how) {
	case PastPlan::How::Still: return mix(base, copy);
	case PastPlan::How::Remake: return mix(mix(base, static_cast<uint64_t>(shift) + 1), values[static_cast<size_t>(std::clamp(frame - first, 0, static_cast<int>(values.size()) - 1))]);
	default: {
		const auto r = recorded.find(frame);
		return r == recorded.end() ? 0 : mix(mix(base, static_cast<uint64_t>(frame) + 7), r->second);
	}
	}
}

//----------------------------------------------------------------------
// 設定と位置

Pose Layers::read_pose(const FILTER_PROC_VIDEO& video, const Body& body, int frame) {
	Pose out{ 0.0f, 0.0f, 0.0f, 0.0f, 0.0f };  // 読めなければ、見えない大きさにする
	OBJECT_IMAGE_PARAM p{};
	if (!video.get_output_image_param(body.handle, (frame - now_.frame) * now_.seconds, &p, sizeof(p))) {
		if (!warned_pose_) log::warn(L"別のレイヤーの位置を読めない");
		warned_pose_ = true;
		return out;
	}
	if (!warned_pose_ && (p.rx != 0.0f || p.ry != 0.0f || p.z != 0.0f)) {
		warned_pose_ = true;
		log::warn(L"別のレイヤーの、X軸・Y軸の回転とZは見ないので、位置がずれます");
	}
	double cx = p.cx * p.sx, cy = p.cy * p.sy;	// 中心座標は、絵の真ん中からのずれ
	Placement{ 0.0, 0.0, 1.0, p.rz }.turn(cx, cy);
	// グループ制御の分は、p には入っていない（docs/05 #20）
	const Placement at = groups_.at(*video.edit, body.layer, body.joins, frame) * Placement{ p.x - cx, p.y - cy, 1.0, p.rz };
	out.x = static_cast<float>(at.x);
	out.y = static_cast<float>(at.y);
	out.scale_x = static_cast<float>(p.sx * at.scale);
	out.scale_y = static_cast<float>(p.sy * at.scale);
	out.angle = static_cast<float>(at.angle);
	return out;
}

void Layers::read_poses(const FILTER_PROC_VIDEO& video, Body& body, bool all) {
	const int first = std::max(body.start, 0), count = std::min(body.end, now_.count - 1) - first + 1;
	const auto same = [](const Pose& a, const Pose& b) {
		constexpr float kSame = 1e-3f;
		return std::abs(a.x - b.x) < kSame && std::abs(a.y - b.y) < kSame && std::abs(a.scale_x - b.scale_x) < kSame && std::abs(a.scale_y - b.scale_y) < kSame && std::abs(a.angle - b.angle) < kSame;
	};
	if (body.first != first || static_cast<int>(body.poses.size()) != count || body.grouped != groups_.version()) all = true;
	body.grouped = groups_.version();
	if (!all) {
		// 設定の文字列に出ない変化を見つけるため、何か所かを比べる
		constexpr int kSamples = 8;
		const auto changed = [&](int frame) { return !same(read_pose(video, body, frame), body.poses[static_cast<size_t>(frame - first)]); };
		all = body.covers(now_.frame) && changed(now_.frame);
		for (int i = 0; i < kSamples && !all; i++) all = changed(first + (count - 1) * i / (kSamples - 1));
		if (!all) return;
	}
	std::vector<Pose> poses;
	for (int i = 0; i < count; i++) poses.push_back(read_pose(video, body, first + i));
	const bool changed = body.first != first || !std::equal(poses.begin(), poses.end(), body.poses.begin(), body.poses.end(), same);
	body.first = first;
	if (!changed) return;
	body.poses = std::move(poses);
	revision_++;
}

// 移動の付いた項目の、そのフレームの値から決まる番号
uint64_t Layers::read_values(const FILTER_PROC_VIDEO& video, const Body& body, int frame) const {
	uint64_t h = 1;
	for (const auto& m : body.plan.moving) {
		double v = 0.0;
		const EFFECT_HANDLE effect = video.edit->get_effect_handle(body.handle, static_cast<int>(m.effect));
		const AliasItem& item = body.alias.effects[m.effect].items[m.item];
		if (effect) video.edit->get_effect_track_value(effect, widen(item.key).c_str(), now_.origin + frame, &v);
		h = mix(h, hash_text(number_like(v, item.value)));
	}
	// 動画は、時間でも絵が変わる
	return body.plan.video ? mix(h, static_cast<uint64_t>(frame - body.start) + 1) : h;
}

void Layers::drop_pictures(Body& body) {
	const std::lock_guard lock(gpu().mutex);
	for (const uint64_t id : body.owned) pictures.erase(id);
	body.owned.clear();
	body.recorded.clear();
}

void Layers::use_record(int number, Body& body, const std::string& why) {
	body.plan = {};
	body.plan.why = why;
	revision_++;
	if (number != kOwn || !quiet_) log::info(L"%ls：過去の絵は、記録した物を使う（%ls）", name_of(number).c_str(), widen(why).c_str());
}

std::wstring Layers::name_of(int number) const { return number == kOwn ? L"「流体化」を掛けた絵" : L"レイヤー" + std::to_wstring(number + 1); }

// 絵の中身に効く設定が変わっていたら、前の絵を捨てて、過去の絵の得方を決め直す
void Layers::take_content(int number, Body& body, std::string content, Alias alias, PastPlan plan) {
	if (content == body.content) return;
	drop_pictures(body);
	body.content = std::move(content);
	body.key = mix(mix(hash_text(body.content), static_cast<uint64_t>(body.id)), static_cast<uint64_t>(body.start));
	body.alias = std::move(alias);
	body.plan = std::move(plan);
	body.values.clear();
	body.copy = next_copy();
	body.replaced = 0;
	body.shift = body.checks = 0;
	body.checked = -1;
	revision_++;
	if (number == kOwn && quiet_) return;
	const wchar_t* const how = body.plan.how == PastPlan::How::Still ? L"今の絵と同じ物を使う" : body.plan.how == PastPlan::How::Remake ? L"設定から作り直す" : L"記録した物を使う";
	const std::wstring why = body.plan.why.empty() ? L"" : L"（" + widen(body.plan.why) + L"）";
	log::info(L"%ls：過去の絵は、%ls%ls", name_of(number).c_str(), how, why.c_str());
}

// 相手の設定を読み、絵の中身が変わっていたら、過去の絵の得方を決め直す
void Layers::read_settings(FILTER_PROC_VIDEO& video, int number, Body& body) {
	EDIT_SECTION& edit = *video.edit;
	std::string placing = object_text(video, body.handle);
	Alias alias = parse_alias(placing);
	const std::vector<EffectKind> kinds = read_kinds(edit, body.handle, alias);
	std::string sections = "\n" + std::to_string(body.end - body.start);
	for (int i = 0; i < edit.get_object_section_num(body.handle); i++) sections += "|" + std::to_string(edit.get_object_section_frame(body.handle, i) - now_.origin - body.start);
	placing += sections;
	for (const auto& k : kinds) placing += k.enabled ? "1" : "0";
	if (placing == body.placing) return read_poses(video, body, false);
	body.placing = std::move(placing);
	PastPlan plan = plan_past(alias, kinds);
	std::string content = content_text(alias, kinds);
	if (kinds.empty()) content = body.placing;
	// 移動や時間で変わる絵では、物の長さと中間点の位置も効く
	if (plan.how != PastPlan::How::Still) content += sections;
	take_content(number, body, std::move(content), std::move(alias), std::move(plan));
	read_poses(video, body, true);
}

// 「流体化」を掛けた絵。設定と位置は、もう読んである
void Layers::read_own(const FILTER_PROC_VIDEO& video, Body& body, const OwnPicture& own) {
	quiet_ = own.quiet;
	if (std::exchange(body.id, own.id) != own.id) body.content.clear();
	body.layer = kOwn;
	body.start = body.first = 0;
	body.end = now_.count - 1;
	body.handle = own.handle;
	take_content(kOwn, body, own.content, own.alias, own.plan);
	if (body.poses != own.poses) {
		body.poses = own.poses;
		revision_++;
	}
	read_all_values(video, body);
}

// 作り直す絵の、全部のフレームの値の番号。今のフレームの値が変わっていたら、読み直す
void Layers::read_all_values(const FILTER_PROC_VIDEO& video, Body& b) {
	if (b.plan.how != PastPlan::How::Remake) return;
	const bool stale = b.values.size() != b.poses.size() || (b.covers(now_.frame) && b.values[static_cast<size_t>(now_.frame - b.first)] != read_values(video, b, now_.frame));
	if (!stale) return;
	b.values.clear();
	for (size_t i = 0; i < b.poses.size(); i++) b.values.push_back(read_values(video, b, b.first + static_cast<int>(i)));
	revision_++;
}

// レイヤーの上の、「流体」と時間の重なる物を並べる
void Layers::read_bodies(FILTER_PROC_VIDEO& video, int number, Layer& layer, bool all) {
	EDIT_SECTION& edit = *video.edit;
	std::vector<Body> found;
	for (int frame = 0; frame < now_.count;) {
		OBJECT_HANDLE object = video.get_image_object(number, (frame - now_.frame) * now_.seconds);
		const bool image = object != nullptr;
		if (!object) object = edit.find_object(number, now_.origin + frame);
		if (!object) break;
		const OBJECT_LAYER_FRAME at = edit.get_object_layer_frame(object);
		const int start = at.start - now_.origin, end = at.end - now_.origin;
		if (end < frame || start >= now_.count) break;
		if (!image) {  // 次の物の始まりから見直す。絵のない物（音など）は飛ばす
			frame = start > frame ? start : end + 1;
			continue;
		}
		Body b;
		b.id = edit.get_object_id(object);
		b.layer = number;
		b.start = start;
		b.end = end;
		b.handle = object;
		found.push_back(std::move(b));
		frame = end + 1;
	}
	const auto same_place = [](const Body& a, const Body& b) { return a.id == b.id && a.start == b.start && a.end == b.end; };
	// 終わりだけが変わっても、変わらない絵なら使い続ける
	const auto goes_on = [&](const Body& o, const Body& b) { return same_place(o, b) || (o.id == b.id && o.start == b.start && o.plan.how == PastPlan::How::Still); };
	for (Body& o : layer.bodies)
		if (std::none_of(found.begin(), found.end(), [&](const Body& b) { return goes_on(o, b); })) drop_pictures(o);
	if (!std::equal(found.begin(), found.end(), layer.bodies.begin(), layer.bodies.end(), same_place)) revision_++;
	for (Body& b : found) {
		const auto before = std::find_if(layer.bodies.begin(), layer.bodies.end(), [&](const Body& o) { return goes_on(o, b); });
		const OBJECT_HANDLE handle = b.handle;
		const int end = b.end;
		if (before != layer.bodies.end()) b = std::move(*before);
		b.handle = handle;
		if (std::exchange(b.end, end) != end) b.placing.clear();  // 設定と位置を見直す
		const bool joins = edit.get_object_flag(handle, OBJECT_FLAG_TYPE::ENABLE_GROUP);
		if (std::exchange(b.joins, joins) != joins) b.grouped = 0;
	}
	layer.bodies = std::move(found);
	// 今のフレームの物のほかは、描くたびに順番に見直す。再生中や書き出し中は変わらないので、少しでよい
	const size_t each = host().edit_state() == EDIT_HANDLE::EDIT_STATE_EDIT ? 16 : 1, count = layer.bodies.size();
	for (size_t i = 0; i < count; i++) {
		Body& b = layer.bodies[i];
		const bool turn = (i + count - layer.next % count) % count < each;
		if (all || turn || b.placing.empty() || b.covers(now_.frame)) read_settings(video, number, b);
		else if (b.grouped != groups_.version()) read_poses(video, b, true);
	}
	layer.next += each;
	for (Body& b : layer.bodies) read_all_values(video, b);
}

//----------------------------------------------------------------------
// 絵

// 動画ファイルから、frame の時刻の絵を読んで、画像リソースにする
bool Layers::upload_video(FILTER_PROC_VIDEO& video, const Body& body, const AliasEffect& effect, int frame) {
	CACHE_HANDLE* const cache = host().cache;
	const std::string *file = find_value(effect, "ファイル"), *position = find_value(effect, "再生位置"), *speed = find_value(effect, "再生速度"), *track = find_value(effect, "トラック"),
					  *loop = find_value(effect, "ループ再生");
	if (!cache || !cache->get_video_file_info || !cache->get_video_file_cache_by_time || !file || !position) return false;
	const std::wstring path = widen(*file);
	VIDEO_INFO info{};
	if (!cache->get_video_file_info(path.c_str(), &info, sizeof(info)) || info.frame_num <= 0) return false;
	VideoTime t;
	t.position = std::atof(position->c_str());
	t.speed = speed ? std::atof(speed->c_str()) / 100.0 : 1.0;
	t.loops = loop && std::atoi(loop->c_str()) != 0;
	for (const auto& m : body.plan.moving) {
		if (&body.alias.effects[m.effect] != &effect || effect.items[m.item].key != "再生位置") continue;
		const EFFECT_HANDLE handle = video.edit->get_effect_handle(body.handle, static_cast<int>(m.effect));
		t.moves = handle && video.edit->get_effect_track_value(handle, L"再生位置", now_.origin + frame, &t.position);
	}
	const double seconds = video_seconds(t, (frame - body.start) * now_.seconds, info.total_time);
	if (seconds < 0.0) return false;
	const double one = info.total_time / info.frame_num, shift = one * kShifts[body.shift].video + std::min(one, now_.seconds) * kShifts[body.shift].frame;
	const CACHE_FILE_IMAGE image = cache->get_video_file_cache_by_time(path.c_str(), track ? std::atoi(track->c_str()) : 0, std::max(seconds + shift, 0.0));
	return image && video.set_image_resource_data(kRemade, image.buffer, image.width, image.height, image.pitch, image.format);
}

// frame の設定の値で、相手の絵を作る。作れなければ nullptr
ID3D11Texture2D* Layers::remake(FILTER_PROC_VIDEO& video, const Body& body, int frame) {
	const OBJECT_IMAGE_PARAM keep = *video.param;  // exec_effect は、今のオブジェクトの位置なども書きかえる（ヘッダー）
	bool ok = false;
	for (size_t e = 0; e < body.alias.effects.size(); e++) {
		const AliasEffect& effect = body.alias.effects[e];
		const EFFECT_HANDLE handle = video.edit->get_effect_handle(body.handle, static_cast<int>(e));
		int type = 0, flag = 0;
		ok = handle && video.edit->get_effect_type_flag(handle, &type, &flag);
		if (!ok) break;
		const bool input = type == EDIT_HANDLE::EFFECT_TYPE_INPUT;
		if (!(flag & EDIT_HANDLE::EFFECT_FLAG_VIDEO) || !(input || (type == EDIT_HANDLE::EFFECT_TYPE_FILTER && video.edit->get_effect_enable(handle)))) continue;
		if (input && body.plan.video) {
			ok = upload_video(video, body, effect, frame);
			if (!ok) break;
			continue;
		}
		std::vector<std::wstring> names;
		std::vector<std::string> values;
		for (size_t i = 0; i < effect.items.size(); i++) {
			names.push_back(widen(effect.items[i].key));
			values.push_back(effect.items[i].value);
			const bool moving = std::any_of(body.plan.moving.begin(), body.plan.moving.end(), [&](const PastPlan::Moving& m) { return m.effect == e && m.item == i; });
			double v = 0.0;
			if (moving && video.edit->get_effect_track_value(handle, names.back().c_str(), now_.origin + frame, &v)) values.back() = number_like(v, values.back());
		}
		std::vector<EFFECT_ITEM_PARAM> params;
		for (size_t i = 0; i < names.size(); i++) params.push_back({ names[i].c_str(), values[i].c_str() });
		ok = video.exec_effect(widen(effect.name).c_str(), params.empty() ? nullptr : params.data(), static_cast<int>(params.size()), kRemade);
		if (!ok) break;
	}
	*video.param = keep;
	return ok ? video.get_image_resource_texture2d(kRemade) : nullptr;
}

// 絵を残す。gpu().mutex を持って呼ぶ
bool Layers::keep(Body& body, int frame, const Use& use, ID3D11Texture2D* image) {
	// 上限を超えたら、また作れる物から捨てる。Still の絵は1枚で全部のフレームに使うので、最後まで残す
	const auto how = body.plan.how;
	const int drop_first = how == PastPlan::How::Remake ? -1 : how == PastPlan::How::Record ? frame : std::numeric_limits<int>::max();
	const uint64_t id = body.picture(frame, use);
	std::wstring error;
	if (!pictures.add(gpu().device, id, image, use.channel, body.shrink(frame, use), drop_first, error)) {
		log::error(L"別のレイヤーの絵を残せない：%ls", error.c_str());
		return false;
	}
	if (how != PastPlan::How::Remake) body.owned.insert(id);
	return true;
}

// 一度残した絵が、上限を超えて捨てられたか。gpu().mutex を持って呼ぶ
bool Layers::lost(const Body& body, int frame, const Use& use) const {
	const uint64_t id = body.picture(frame, use);
	return body.owned.count(id) && !pictures.has(id);
}

// 捨てられた絵を写し直すために、番号を変える（同じ番号のままだと、前の絵で計算した結果と混ざる）
void Layers::renew(Body& body, int frame) {
	if (body.plan.how == PastPlan::How::Record) {
		body.recorded.erase(frame);
	} else {
		drop_pictures(body);
		body.copy = next_copy();
	}
	revision_++;
}

// frame の絵を作り直して残す
bool Layers::make(FILTER_PROC_VIDEO& video, Body& body, int frame, const Use& use) {
	ID3D11Texture2D* const image = remake(video, body, frame);
	if (!image) return false;
	const std::lock_guard lock(gpu().mutex);
	const sim::StateScope scope(gpu().device);
	return keep(body, frame, use, image);
}

// 作り直した絵が本物と違ったとき、次のやり方にする。もうなければ、記録を使うことにして false
bool Layers::next_shift(int number, Body& body) {
	body.checks = 0;
	revision_++;
	if (body.plan.video && body.shift + 1 < static_cast<int>(std::size(kShifts))) {
		body.shift++;
		return true;
	}
	body.shift = 0;
	use_record(number, body, body.plan.how == PastPlan::How::Still ? "設定が同じでも、絵が変わる" : "作り直した絵が、本物と違う");
	return false;
}

// 作り直した絵が、本物（今のフレームの絵）と同じかを確かめる
void Layers::verify(FILTER_PROC_VIDEO& video, int number, Body& body, ID3D11Texture2D* real, const Use& use) {
	const auto kept = [&] {
		const std::lock_guard lock(gpu().mutex);
		return pictures.has(body.picture(now_.frame, use));
	};
	body.checked = now_.frame;
	do {
		// もうある絵は、作り直さない。作るたびに色の丸めが少し違うことがあり、取り替えると、前の絵で計算した結果と混ざる
		if (!kept() && !make(video, body, now_.frame, use)) return use_record(number, body, "過去の絵を作り直せない");
		const std::lock_guard lock(gpu().mutex);
		const sim::StateScope scope(gpu().device);
		const uint64_t id = body.picture(now_.frame, use);
		pictures.collect(gpu().device, true);
		pictures.compare(gpu().device, id, real);
		const auto answer = pictures.collect(gpu().device, true);
		if (answer.empty() || answer.back().same) {
			body.checks++;
			return;
		}
		pictures.erase(id);
	} while (next_shift(number, body));
}

// レイヤーの、今のフレームの絵を写す。読めなければ nullptr
ID3D11Texture2D* Layers::read_picture(FILTER_PROC_VIDEO& video, int number, Layer& layer) const {
	const std::wstring from = L"layer:" + std::to_wstring(number) + L"+";  // 「+」は、相手に付いた効果も入れる
	ID3D11Texture2D* const real = video.copy_image_resource(kReal, from.c_str()) ? video.get_image_resource_texture2d(kReal) : nullptr;
	if (!real) {
		if (!layer.unreadable) log::warn(L"レイヤー%d の絵を読めない", number + 1);
	}
	layer.unreadable = !real;
	return real;
}

// 今のフレームの絵 real を、記録するか、残してある絵と見比べる
void Layers::take_now(FILTER_PROC_VIDEO& video, int number, Body& body, ID3D11Texture2D* real) {
	constexpr int kChecks = 4;	// 同じコマが続くと丸め方の違いが出ないので、何フレームかで確かめる
	if (body.plan.how == PastPlan::How::Remake && body.checks < kChecks && body.checked != now_.frame) verify(video, number, body, real, *std::find_if(uses_.begin(), uses_.end(), [&](const Use& u) { return u.layer == number; }));

	const auto gone = [&] {
		const std::lock_guard lock(gpu().mutex);
		return std::any_of(uses_.begin(), uses_.end(), [&](const Use& use) { return use.layer == number && lost(body, now_.frame, use); });
	};
	if (gone()) renew(body, now_.frame);

	for (const Use& use : uses_) {
		if (use.layer != number) continue;
		const auto kept = [&] {
			const std::lock_guard lock(gpu().mutex);
			return pictures.has(body.picture(now_.frame, use));
		};
		// 作り直した絵と本物は、色の丸めが少し違うことがある。混ぜると、同じフレームの結果が変わる（v0.3.1 の実機）。作り直せる物では、本物は見比べるだけにする
		if (body.plan.how == PastPlan::How::Remake && !kept() && !make(video, body, now_.frame, use)) use_record(number, body, "過去の絵を作り直せない");
		const bool record = body.plan.how == PastPlan::How::Record;
		if (record && body.recorded.try_emplace(now_.frame, next_copy()).second) revision_++;

		const std::lock_guard lock(gpu().mutex);
		const sim::StateScope scope(gpu().device);
		const uint64_t id = body.picture(now_.frame, use);
		if (pictures.has(id)) pictures.compare(gpu().device, id, real);
		else if (!keep(body, now_.frame, use, real) && record) body.recorded.erase(now_.frame);
	}
}

// 見比べた答えを受け取る。違っていた絵は、使うのをやめる
void Layers::collect() {
	for (const auto& answer : pictures.collect(gpu().device)) {
		if (answer.same) continue;
		if (answer.id == own_) own_changes_ = true;
		for (const Use& use : uses_) {
			const auto layer = layers_.find(use.layer);
			if (layer == layers_.end()) continue;
			for (Body& b : layer->second.bodies) {
				if (b.plan.how != PastPlan::How::Record) {
					bool used = false;
					for (size_t i = 0; i < b.poses.size() && !used; i++) used = b.picture(b.first + static_cast<int>(i), use) == answer.id;
					if (used) next_shift(use.layer, b);
					continue;
				}
				const auto r = std::find_if(b.recorded.begin(), b.recorded.end(), [&](const auto& v) { return b.picture(v.first, use) == answer.id; });
				constexpr int kMost = 100;	// 描くたびに変わる絵もあるので、何度も取り替えない
				if (r == b.recorded.end() || b.replaced >= kMost) continue;
				if (++b.replaced == 1) log::info(L"%ls：%d フレーム目の絵が、前に記録した物と違ったので、取り替える", name_of(use.layer).c_str(), r->first);
				if (b.replaced == kMost) log::warn(L"%ls：描くたびに絵が変わるので、結果が毎回変わることがあります", name_of(use.layer).c_str());
				b.recorded.erase(r);
				revision_++;
			}
		}
	}
}

//----------------------------------------------------------------------

void Layers::read(FILTER_PROC_VIDEO& video, const std::vector<Use>& uses, bool saving, const OwnPicture& own) {
	const OBJECT_INFO& o = *video.object;
	const bool all = saving && !saving_;  // 書き出しの始めには、全部を見直す
	saving_ = saving;
	now_ = { o.frame, std::max(o.frame_e - o.frame_s + 1, 1), static_cast<double>(std::max(video.scene->scale, 1)) / std::max(video.scene->rate, 1), o.frame_s };
	if (uses_ != uses) revision_++;
	uses_ = uses;
	std::erase_if(layers_, [&](auto& l) {
		if (std::any_of(uses.begin(), uses.end(), [&](const Use& u) { return u.layer == l.first; })) return false;
		for (Body& b : l.second.bodies) drop_pictures(b);
		return true;
	});
	if (uses.empty()) return;
	{
		const std::lock_guard lock(gpu().mutex);
		collect();
	}
	int last = kOwn;
	for (const Use& u : uses) {
		layers_.try_emplace(u.layer);
		last = std::max(last, u.layer);
	}
	if (last != kOwn) groups_.read(video, last, all);
	for (auto& [number, layer] : layers_) {
		if (number == kOwn) {
			if (layer.bodies.empty()) layer.bodies.emplace_back();
			read_own(video, layer.bodies.front(), own);
			take_now(video, number, layer.bodies.front(), own.image);
			continue;
		}
		read_bodies(video, number, layer, all);
		const auto body = std::find_if(layer.bodies.begin(), layer.bodies.end(), [&](const Body& b) { return b.covers(now_.frame); });
		if (body == layer.bodies.end()) continue;
		if (ID3D11Texture2D* const real = read_picture(video, number, layer)) take_now(video, number, *body, real);
	}
	video.release_image_resource(kReal);
	video.release_image_resource(kRemade);
}

bool Layers::keep_own(uint64_t id, ID3D11Texture2D* image) {
	const std::lock_guard lock(gpu().mutex);
	const sim::StateScope scope(gpu().device);
	collect();
	if (own_ != id) {
		if (own_) pictures.erase(own_);
		own_ = id;
		own_changes_ = false;
	}
	if (own_changes_) return false;
	if (pictures.keep(id)) {
		pictures.compare(gpu().device, id, image);
		return true;
	}
	std::wstring error;
	// 力を掛ける所を決めるだけなので、大きさは半分でよい。1枚で全部のフレームに使うので、最後まで残す
	if (pictures.add(gpu().device, id, image, Channel::Alpha, 2.0, std::numeric_limits<int>::max(), error)) return true;
	log::error(L"「流体化」を掛けた絵の形を残せない：%ls", error.c_str());
	return false;
}

void Layers::fill(std::vector<FrameParams>& frames) const {
	for (const Use& u : uses_) {
		const auto layer = layers_.find(u.layer);
		for (int i = 0; i < static_cast<int>(frames.size()); i++) {
			with(frames[static_cast<size_t>(i)], u, [&](auto& s) {
				s.channel = u.channel;
				s.picture = 0;
				s.body = 0;
			});
		}
		if (layer == layers_.end()) continue;
		for (size_t n = 0; n < layer->second.bodies.size(); n++) {
			const Body& b = layer->second.bodies[n];
			for (size_t p = 0; p < b.poses.size(); p++) {
				const int frame = b.first + static_cast<int>(p);
				if (frame >= static_cast<int>(frames.size())) break;
				with(frames[static_cast<size_t>(frame)], u, [&](auto& s) {
					const Pose& pose = b.poses[p];
					s.x = pose.x;
					s.y = pose.y;
					s.width = pose.scale_x;
					s.height = pose.scale_y;
					s.angle = pose.angle;
					s.body = static_cast<int>(n) + 1;
					s.picture = b.picture(frame, u);
				});
			}
		}
	}
}

bool Layers::prepare(FILTER_PROC_VIDEO& video, const Record& record, int from, int last) {
	std::vector<uint64_t> kept;	 // この回に使う絵。用意している間に捨てられないように、kKeep 個までにする
	for (int i = from; i <= last && kept.size() < sim::Pictures::kKeep; i++) {
		const int frame = std::clamp(i, 0, now_.count - 1);	 // 始まる前は、始まりの絵
		for (const Use& u : uses_) {
			const FrameParams& p = record.at(frame);
			const auto [there, picture] = with(p, u, [](const auto& s) { return std::pair(s.body != 0, s.picture); });
			if (!there || (!u.obstacle && !emits(record.setup, p.sources[static_cast<size_t>(u.index)], i))) continue;
			if (!picture) {
				if (i == from) return false;
				continue;
			}
			if (std::find(kept.begin(), kept.end(), picture) != kept.end()) continue;
			kept.push_back(picture);
			{
				const std::lock_guard lock(gpu().mutex);
				if (pictures.keep(picture)) continue;
			}
			auto& bodies = layers_[u.layer].bodies;
			const auto body = std::find_if(bodies.begin(), bodies.end(), [&](const Body& b) { return b.covers(frame); });
			if (body == bodies.end()) return false;
			if (body->plan.how == PastPlan::How::Record || body->owned.count(picture)) {  // 記録した絵は、捨てたらもう作れない
				renew(*body, frame);
				return true;
			}
			if (make(video, *body, frame, u)) continue;
			use_record(u.layer, *body, "過去の絵を作り直せない");
			return true;
		}
	}
	video.release_image_resource(kRemade);
	return true;
}

} // namespace f2d

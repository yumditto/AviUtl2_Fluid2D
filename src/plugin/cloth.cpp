#include "cloth.h"

#include <d3d11.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/placement.h"
#include "core/sheet.h"
#include "host.h"
#include "log.h"
#include "text.h"

namespace f2d {

namespace {

bool same(const Pose& a, const Pose& b) {
	constexpr float kSame = 1e-3f;
	return std::abs(a.x - b.x) < kSame && std::abs(a.y - b.y) < kSame && std::abs(a.scale_x - b.scale_x) < kSame && std::abs(a.scale_y - b.scale_y) < kSame && std::abs(a.angle - b.angle) < kSame;
}

// 出力の項目の値 out に、前に掛かった効果が動かした分 moved を重ねた、絵の真ん中の位置、拡大率、角度
Pose pose_of(const OBJECT_IMAGE_PARAM& out, const OBJECT_IMAGE_PARAM& moved) {
	const double sx = out.sx * moved.sx, sy = out.sy * moved.sy, angle = out.rz + moved.rz;
	double cx = (out.cx + moved.cx) * sx, cy = (out.cy + moved.cy) * sy;  // 中心座標は、絵の真ん中からのずれ
	Placement{ 0.0, 0.0, 1.0, angle }.turn(cx, cy);
	const auto f = [](double v) { return static_cast<float>(v); };
	return { f(out.x + moved.x - cx), f(out.y + moved.y - cy), f(sx), f(sy), f(angle) };
}

OBJECT_IMAGE_PARAM unmoved() {
	OBJECT_IMAGE_PARAM p{};
	p.sx = p.sy = p.sz = p.alpha = 1.0f;
	return p;
}

bool flat(const OBJECT_IMAGE_PARAM& p) { return p.rx == 0.0f && p.ry == 0.0f && p.z == 0.0f; }

// 画面の上の置き方 p を、置き方 base の絵から見た物にする。縦と横の拡大率が違うと、回っている分は、おおよそになる
Pose seen_from(const Pose& base, const Pose& p) {
	double x = p.x - base.x, y = p.y - base.y;
	Placement{ 0.0, 0.0, 1.0, -base.angle }.turn(x, y);
	const auto part = [](double v, float scale) { return static_cast<float>(scale != 0.0f ? v / scale : 0.0); };
	return { part(x, base.scale_x), part(y, base.scale_y), part(p.scale_x, base.scale_x), part(p.scale_y, base.scale_y), p.angle - base.angle };
}

} // namespace

// この効果より前の設定を見て、絵がフレームごとに変わるかと、過去の絵の得方を決める
void Cloth::read_settings(const FILTER_PROC_VIDEO& video) {
	const OBJECT_INFO& object = *video.object;
	EDIT_SECTION& edit = *video.edit;
	own_.handle = object.handle;
	own_.id = object.id;
	// グループ制御などに付けて、ほかの物に掛かっているときは、その物の設定を読めない
	const bool readable = object.handle && object.layer == object.effect_layer;
	std::string now = readable ? object_text(video, object.handle) : "";
	Alias alias = parse_alias(now);
	std::vector<EffectKind> kinds = read_kinds(edit, object.handle, alias);
	std::string sections = "\n" + std::to_string(object.frame_e - object.frame_s);
	for (int i = 0; readable && i < edit.get_object_section_num(object.handle); i++) sections += "|" + std::to_string(edit.get_object_section_frame(object.handle, i) - object.frame_s);
	const std::string number = "\n" + std::to_string(object.index) + "/" + std::to_string(object.num);
	now += sections + number + "\n";
	for (const auto& k : kinds) now += k.enabled ? "1" : "0";
	if (now == text_) return;
	text_ = std::move(now);
	moves_.clear();
	size_t mine = 0;
	while (mine < kinds.size() && edit.get_effect_handle(object.handle, static_cast<int>(mine)) != object.effect_handle) mine++;
	const bool found = mine < kinds.size();
	alias.effects.resize(found ? mine : 0);
	kinds.resize(found ? mine : 0);
	own_.plan = {};
	if (found) own_.plan = plan_past(alias, kinds);
	else own_.plan.why = "設定を読めない";
	// 1文字だけの絵などは、設定から作り直せない
	if (object.num != 1 && own_.plan.how == PastPlan::How::Remake) {
		own_.plan = {};
		own_.plan.why = "個別オブジェクト";
	}
	own_.content = found ? content_text(alias, kinds) : text_;
	if (own_.plan.how != PastPlan::How::Still) own_.content += sections;
	own_.content += number;
	own_.alias = std::move(alias);
}

void Cloth::read_places(const FILTER_PROC_VIDEO& video) {
	const OBJECT_INFO& object = *video.object;
	const int count = std::max(object.frame_e - object.frame_s + 1, 1);
	const double seconds = static_cast<double>(std::max(video.scene->scale, 1)) / std::max(video.scene->rate, 1);
	const auto at = [&](int frame) {
		OBJECT_IMAGE_PARAM out{};
		if (whole_) return unmoved();
		return video.get_output_image_param(nullptr, (frame - object.frame) * seconds, &out, sizeof(out)) ? out : out_;
	};
	if (static_cast<int>(places_.size()) == count) {
		// 設定の文字列に出ない変化もあるので、何か所かを比べる
		constexpr int kSamples = 8;
		const auto held = [&](int frame) {
			const OBJECT_IMAGE_PARAM now = at(frame), &before = places_[static_cast<size_t>(frame)];
			return same(pose_of(now, unmoved()), pose_of(before, unmoved())) && flat(now) == flat(before);
		};
		bool kept = held(std::clamp(object.frame, 0, count - 1));
		for (int i = 0; i < kSamples && kept; i++) kept = held((count - 1) * i / (kSamples - 1));
		if (kept) return;
	}
	places_.clear();
	for (int i = 0; i < count; i++) places_.push_back(at(i));
	flat_ = std::all_of(places_.begin(), places_.end(), flat);
	revision_++;
}

// 画面全体を計算するか、絵のまわりだけにするかを決める。width と height は、今のフレームの絵の大きさ
void Cloth::choose_area(const FILTER_PROC_VIDEO& video, const ui::FluidizeItems& ui, int width, int height) {
	const OBJECT_INFO& object = *video.object;
	std::wstring why;  // 「画面全体」を選んでいても、絵のまわりだけにする理由
	if (object.num != 1) why = L"文字ごとなどに分かれた個別オブジェクト（" + std::to_wstring(object.num) + L"個）なので、1つずつ";
	else if (object.is_camera_target()) why = L"カメラ制御の対象なので";
	else if (!flat_) why = L"X軸・Y軸の回転かZがあるので";
	const bool around = !whole_ && (ui.range->value == ui::kRangeImage || !why.empty());
	if (around != around_) revision_++;
	around_ = around;
	if (ui.range->value == ui::kRangeImage) why.clear();
	if (!whole_ && !why.empty() && why != told_area_ && object.index == 0) log::info(L"「流体化」は、%ls、「絵のまわり」だけを計算する", why.c_str());
	told_area_ = why;
	if (!around_) {
		area_ = output_ = { video.scene->width, video.scene->height };
		edge_ = 0.0;
		return;
	}
	const int margin = static_cast<int>(std::lround(ui.margin->value));
	area_ = { area_around(width, margin), area_around(height, margin) };
	output_ = { output_around(width, area_.width), output_around(height, area_.height) };
	constexpr double kEdge = 48.0;
	edge_ = std::clamp(std::min(output_.width - width, output_.height - height) * 0.5, 0.0, kEdge);
}

Pose Cloth::pose_at(size_t frame) const {
	// 出す絵の真ん中は、計算する範囲の真ん中から、半画素ずれることがある
	if (around_) return { static_cast<float>(output_.width - area_.width) * 0.5f, static_cast<float>(output_.height - area_.height) * 0.5f };
	const auto move = moves_.find(static_cast<int>(frame));
	return pose_of(places_[std::min(frame, places_.size() - 1)], adds_ ? moved_ : move != moves_.end() ? move->second : unmoved());
}

// 「絵を出し続ける」ときの、過去の絵の用意
void Cloth::read_own(const FILTER_PROC_VIDEO& video, ID3D11Texture2D* image) {
	const OBJECT_INFO& object = *video.object;
	own_.image = image;
	own_.quiet = object.index != 0;
	adds_ = own_.plan.how != PastPlan::How::Record;
	if (!adds_) moves_[object.frame] = moved_;
	own_.poses.resize(places_.size());
	for (size_t i = 0; i < places_.size(); i++) own_.poses[i] = pose_at(i);
}

bool Cloth::read(FILTER_PROC_VIDEO& video, const ui::FluidizeItems& ui, Layers& layers, ID3D11Texture2D* image) {
	const OBJECT_INFO& object = *video.object;
	D3D11_TEXTURE2D_DESC d{};
	image->GetDesc(&d);
	out_ = moved_ = unmoved();
	whole_ = object.is_filter_object();
	if (std::exchange(number_, object.index) != object.index) revision_++;
	if (!whole_) {
		if (!video.get_output_image_param(nullptr, 0.0, &out_, sizeof(out_))) return false;
		moved_ = *video.param;
		read_settings(video);
	}
	read_places(video);
	choose_area(video, ui, static_cast<int>(d.Width), static_cast<int>(d.Height));
	// 画面全体の絵は、全部をおおい続けるので、出し続けても何も見えない
	const bool emits = ui.emit->value && !whole_;
	if (std::exchange(emits_, emits) != emits) revision_++;
	uint64_t key = 0;
	adds_ = false;
	if (emits_) {
		read_own(video, image);
	} else if (!whole_) {
		moves_.clear();
		if (own_.plan.how == PastPlan::How::Still) key = hash_text(own_.content + "," + std::to_string(d.Width) + "," + std::to_string(d.Height)) | 1;
		if (key && !layers.keep_own(key, image)) key = 0;
		adds_ = key != 0;
		if (!told_changes_ && !key && object.index == 0) {
			told_changes_ = true;
			log::info(L"「流体化」を掛けた絵は時間で変わるので、計算する範囲の全体に力を掛ける");
		}
	}
	if (std::exchange(picture_, key) != key) revision_++;
	seen_ = whole_ || around_ ? Pose{} : pose_of(out_, moved_);
	return true;
}

void Cloth::fill(std::vector<FrameParams>& frames) const {
	constexpr double kApart = 1009.0;  // 個別オブジェクトごとに、乱れとしずくの模様を変える
	for (size_t i = 0; i < frames.size(); i++) {
		FrameParams& p = frames[i];
		p.turb_seed += number_ * kApart;
		if (!emits_) {
			p.sheet.pose = whole_ || around_ || places_.empty() ? Pose{} : pose_at(i);
			p.sheet.picture = picture_;
		}
		if (!around_ || places_.empty()) continue;
		// 障害物にしたレイヤーは、画面で見えるとおりに当たるように、絵から見た位置にする
		const Pose base = pose_of(places_[std::min(i, places_.size() - 1)], adds_ ? moved_ : unmoved());
		for (ObstacleParams& o : p.obstacles) {
			if (o.kind != ObstacleKind::Layer || !o.body) continue;
			const Pose at = seen_from(base, { o.x, o.y, o.width, o.height, o.angle });
			o.x = at.x;
			o.y = at.y;
			o.width = at.scale_x;
			o.height = at.scale_y;
			o.angle = at.angle;
		}
	}
}

void Cloth::cancel(OBJECT_IMAGE_PARAM& p) const {
	if (whole_ || around_) return;
	p.x = -out_.x;
	p.y = -out_.y;
	p.z = -out_.z;
	p.rx = -out_.rx;
	p.ry = -out_.ry;
	p.rz = -out_.rz;
	p.sx = 1.0f / out_.sx;
	p.sy = 1.0f / out_.sy;
	p.cx = -out_.cx;
	p.cy = -out_.cy;
	p.cz = -out_.cz;
}

} // namespace f2d

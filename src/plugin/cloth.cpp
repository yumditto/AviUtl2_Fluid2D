#include "cloth.h"

#include <d3d11.h>

#include <algorithm>
#include <cmath>
#include <utility>

#include "core/past.h"
#include "core/placement.h"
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

} // namespace

// この効果より前の設定を見て、どのフレームでも同じ絵か。同じなら、中身から決まる番号を key に入れる
bool Cloth::steady(const FILTER_PROC_VIDEO& video, uint64_t& key) {
	const OBJECT_INFO& object = *video.object;
	EDIT_SECTION& edit = *video.edit;
	key = 0;
	// グループ制御などに付けて、ほかの物に掛かっているときは、その物の設定を読めない
	if (!object.handle || object.layer != object.effect_layer) return false;
	const char* const text = edit.get_object_alias(object.handle);
	std::string now = text ? text : "";	 // 次に文字列を返す関数を呼ぶと消えるので写す
	if (now == text_ && !now.empty()) return (key = key_) != 0;
	text_ = std::move(now);
	key_ = 0;
	Alias alias = parse_alias(text_);
	std::vector<EffectKind> kinds = read_kinds(edit, object.handle, alias);
	size_t own = 0;
	while (own < kinds.size() && edit.get_effect_handle(object.handle, static_cast<int>(own)) != object.effect_handle) own++;
	if (own >= kinds.size()) return false;
	alias.effects.resize(own);
	kinds.resize(own);
	const PastPlan plan = plan_past(alias, kinds);
	if (plan.how == PastPlan::How::Still) key_ = hash_text(content_text(alias, kinds)) | 1;
	return (key = key_) != 0;
}

Pose Cloth::pose_at(const FILTER_PROC_VIDEO& video, double offset) const {
	OBJECT_IMAGE_PARAM out{};
	if (!video.get_output_image_param(nullptr, offset, &out, sizeof(out))) out = out_;
	return pose_of(out, adds_ ? moved_ : unmoved());
}

void Cloth::read_poses(const FILTER_PROC_VIDEO& video) {
	const OBJECT_INFO& object = *video.object;
	const int count = std::max(object.frame_e - object.frame_s + 1, 1);
	const double seconds = static_cast<double>(std::max(video.scene->scale, 1)) / std::max(video.scene->rate, 1);
	const auto at = [&](int frame) { return pose_at(video, (frame - object.frame) * seconds); };
	if (static_cast<int>(poses_.size()) == count) {
		// 設定の文字列に出ない変化もあるので、何か所かを比べる
		constexpr int kSamples = 8;
		const auto held = [&](int frame) { return same(at(frame), poses_[static_cast<size_t>(frame)]); };
		bool kept = held(std::clamp(object.frame, 0, count - 1));
		for (int i = 0; i < kSamples && kept; i++) kept = held((count - 1) * i / (kSamples - 1));
		if (kept) return;
	}
	std::vector<Pose> poses;
	for (int i = 0; i < count; i++) poses.push_back(whole_ ? Pose{} : at(i));
	poses_ = std::move(poses);
	revision_++;
}

bool Cloth::read(FILTER_PROC_VIDEO& video, Layers& layers, ID3D11Texture2D* image) {
	const OBJECT_INFO& object = *video.object;
	out_ = moved_ = unmoved();
	whole_ = object.is_filter_object();
	adds_ = false;
	uint64_t key = 0;
	if (!whole_) {
		if (!video.get_output_image_param(nullptr, 0.0, &out_, sizeof(out_))) return false;
		moved_ = *video.param;
		if (!warned_pose_ && (out_.rx != 0.0f || out_.ry != 0.0f || out_.z != 0.0f)) {
			warned_pose_ = true;
			log::warn(L"「流体化」は、X軸・Y軸の回転とZを打ち消せないので、絵の位置や形がずれることがあります");
		}
		if (steady(video, key)) {
			D3D11_TEXTURE2D_DESC d{};
			image->GetDesc(&d);
			key = hash_text(std::to_string(key) + "," + std::to_string(d.Width) + "," + std::to_string(d.Height)) | 1;
			if (!layers.keep_own(key, image)) key = 0;
		}
		adds_ = key != 0;
	}
	if (std::exchange(picture_, key) != key) revision_++;
	if (!whole_ && !told_ && !key) {
		told_ = true;
		log::info(L"「流体化」を掛けた絵は時間で変わるので、画面の全体に力を掛ける");
	}
	read_poses(video);
	seen_ = whole_ ? Pose{} : pose_of(out_, moved_);
	return true;
}

void Cloth::fill(std::vector<FrameParams>& frames) const {
	for (size_t i = 0; i < frames.size(); i++) {
		frames[i].sheet.pose = poses_.empty() ? Pose{} : poses_[std::min(i, poses_.size() - 1)];
		frames[i].sheet.picture = picture_;
	}
}

void Cloth::cancel(OBJECT_IMAGE_PARAM& p) const {
	if (whole_) return;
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

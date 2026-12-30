#include "anchors.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <numbers>
#include <utility>

#include "items.h"

namespace f2d::anchors {

namespace {

constexpr float kDegree = 180.0f / std::numbers::pi_v<float>;
constexpr float kArm = 60.0f;  // 形の縁から、向きのアンカーまで（px）

struct Point {
	float x, y;
};
Point operator+(Point a, Point b) { return { a.x + b.x, a.y + b.y }; }
Point polar(float degree, float length) { return { std::cos(degree / kDegree) * length, std::sin(degree / kDegree) * length }; }

// 1つの発生源の、つまめる物
enum Part { kStart = 0, kEnd, kDirection, kAngle, kParts };

// 向きのアンカーを動かすときに要る物（ドラッグを始めたときの値が渡される）
struct Turn {
	Point center;
	float degree;
};

// ドラッグで書き換える値の番号。移動があるときは、選んでいる区間の番号を渡す（AutoFill の実機で確かめた）
int value_index(const ANCHOR_SECTION& anchor) {
	const EDIT_SECTION* const e = anchor.edit;
	if (!e || !e->get_focus_object_section || !e->get_object_section_num || !anchor.object) return 0;
	return std::clamp(e->get_focus_object_section(), 0, std::max(e->get_object_section_num(anchor.object) - 1, 0));
}
void set(const ANCHOR_SECTION& anchor, FILTER_ITEM_TRACK* item, float value) {
	anchor.set_filter_item_track_value(item, value_index(anchor), std::clamp(value, static_cast<float>(item->s), static_cast<float>(item->e)));
}

const ui::SourceItems& source_of(const ANCHOR_SECTION& anchor) { return ui::fluid().source[std::clamp(anchor.index / kParts, 0, kMaxSources - 1)]; }

void on_move(ANCHOR_SECTION* anchor) {
	const auto& s = source_of(*anchor);
	const bool end = anchor->index % kParts == kEnd;
	set(*anchor, end ? s.x2 : s.x, anchor->x);
	set(*anchor, end ? s.y2 : s.y, anchor->y);
}

void on_turn(ANCHOR_SECTION* anchor) {
	if (!anchor->param) return;
	const auto& s = source_of(*anchor);
	const Turn& t = *static_cast<const Turn*>(anchor->param);
	const float degree = std::atan2(anchor->y - t.center.y, anchor->x - t.center.x) * kDegree;
	// 何回転もしている値を保つため、始めの値にいちばん近い角度にする
	set(*anchor, anchor->index % kParts == kAngle ? s.angle : s.direction, t.degree + std::remainder(degree - t.degree, 360.0f));
}

void line(const ANCHOR_HANDLE& a, Point from, Point to) { a.set_anchor_line(from.x, from.y, 0.0f, to.x, to.y, 0.0f, 0); }

void circle(const ANCHOR_HANDLE& a, Point center, float radius) {
	constexpr int kSides = 32;
	for (int i = 0; i < kSides; i++) line(a, center + polar(360.0f * i / kSides, radius), center + polar(360.0f * (i + 1) / kSides, radius));
}

} // namespace

void place_sources(const FILTER_PROC_VIDEO& video) {
	const ANCHOR_HANDLE* const a = video.anchor;
	if (!a) return;
	const auto& ui = ui::fluid();
	const float half_x = video.scene->width * 0.5f, half_y = video.scene->height * 0.5f;
	for (int k = 0; k < std::min(ui.source_count->value, kMaxSources); k++) {
		const auto& s = ui.source[k];
		const auto of = [](const FILTER_ITEM_TRACK* item) { return static_cast<float>(item->value); };
		const auto move = [&](Part part, Point p) { a->set_anchor_move_point(k * kParts + part, p.x, p.y, 0.0f, 0, &on_move); };
		const auto turn = [&](Part part, Point center, float degree, float length) {
			Turn t{ center, degree };
			const Point p = center + polar(degree, length);
			line(*a, center, p);
			a->set_anchor_move_point_param(k * kParts + part, p.x, p.y, 0.0f, ANCHOR_HANDLE::FLAG_SMALL_POINT, &t, sizeof(t), &on_turn);
		};
		const Point start{ of(s.x), of(s.y) };
		const float direction = of(s.direction);
		switch (s.kind->value) {
		case ui::kSourcePoint:
		case ui::kSourceCircle: {
			const float radius = of(s.size) * 0.5f;
			circle(*a, start, radius);
			turn(kDirection, start, direction, radius + kArm);
			move(kStart, start);
			break;
		}
		case ui::kSourceLine: {
			const Point end{ of(s.x2), of(s.y2) };
			line(*a, start, end);
			turn(kDirection, { (start.x + end.x) * 0.5f, (start.y + end.y) * 0.5f }, direction, of(s.size) * 0.5f + kArm);
			move(kStart, start);
			move(kEnd, end);
			break;
		}
		case ui::kSourceBox: {
			const float angle = of(s.angle), w = of(s.width) * 0.5f, h = of(s.height) * 0.5f;
			Point corner[4];
			for (int i = 0; i < 4; i++) corner[i] = start + polar(angle, i == 0 || i == 3 ? -w : w) + polar(angle + 90.0f, i < 2 ? -h : h);
			for (int i = 0; i < 4; i++) line(*a, corner[i], corner[(i + 1) % 4]);
			// 四角の中を通る長さに合わせて、アンカーを外に出す
			const float c = std::abs(std::cos((direction - angle) / kDegree)), n = std::abs(std::sin((direction - angle) / kDegree));
			turn(kDirection, start, direction, std::min(c > 1e-3f ? w / c : 1e6f, n > 1e-3f ? h / n : 1e6f) + kArm);
			turn(kAngle, start, angle, w);
			move(kStart, start);
			break;
		}
		case ui::kSourceEdge: {
			const int edge = s.edge->value;
			const Point middle{ edge == ui::kEdgeLeft ? -half_x : edge == ui::kEdgeRight ? half_x : 0.0f, edge == ui::kEdgeTop ? -half_y : edge == ui::kEdgeBottom ? half_y : 0.0f };
			turn(kDirection, middle, direction, kArm);
			break;
		}
		default: break;
		}
	}
}

} // namespace f2d::anchors

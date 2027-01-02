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

// 1つの発生源か障害物か力の場の、つまめる物
enum Part { kStart = 0, kEnd, kDirection, kAngle, kParts };
// アンカーの番号では、発生源、障害物、力の場の順に続く
constexpr int kFirstObstacle = kMaxSources, kFirstForce = kFirstObstacle + kMaxObstacles;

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

// アンカーをドラッグしたときに書き換える項目
struct Target {
	FILTER_ITEM_TRACK *x, *y;
};
Target position_of(const ANCHOR_SECTION& anchor, const ui::EffectItems& items) {
	const int k = anchor.index / kParts;
	const auto& ui = items.common;
	if (k >= kFirstForce) return { ui.force[k - kFirstForce].x, ui.force[k - kFirstForce].y };
	if (k >= kFirstObstacle) return { ui.obstacle[k - kFirstObstacle].x, ui.obstacle[k - kFirstObstacle].y };
	const auto& s = ui::fluid().source[k];
	return anchor.index % kParts == kEnd ? Target{ s.x2, s.y2 } : Target{ s.x, s.y };
}
FILTER_ITEM_TRACK* turn_of(const ANCHOR_SECTION& anchor, const ui::EffectItems& items) {
	const int k = anchor.index / kParts;
	const auto& ui = items.common;
	if (k >= kFirstForce) return ui.force[k - kFirstForce].direction;
	if (k >= kFirstObstacle) return ui.obstacle[k - kFirstObstacle].angle;
	return anchor.index % kParts == kAngle ? ui::fluid().source[k].angle : ui::fluid().source[k].direction;
}
bool known(const ANCHOR_SECTION& anchor) { return anchor.index >= 0 && anchor.index < (kFirstForce + kMaxForces) * kParts; }

// 本体に渡す関数。items は、どちらの効果のアンカーか
template <const ui::EffectItems& (*items)()>
void on_move(ANCHOR_SECTION* anchor) {
	if (!known(*anchor)) return;
	const Target to = position_of(*anchor, items());
	set(*anchor, to.x, anchor->x);
	set(*anchor, to.y, anchor->y);
}

template <const ui::EffectItems& (*items)()>
void on_turn(ANCHOR_SECTION* anchor) {
	if (!known(*anchor) || !anchor->param) return;
	const Turn& t = *static_cast<const Turn*>(anchor->param);
	const float degree = std::atan2(anchor->y - t.center.y, anchor->x - t.center.x) * kDegree;
	// 何回転もしている値を保つため、始めの値にいちばん近い角度にする
	set(*anchor, turn_of(*anchor, items()), t.degree + std::remainder(degree - t.degree, 360.0f));
}

// アンカーを置く所
struct Board {
	const ANCHOR_HANDLE& handle;
	bool fluidize;	 // どちらの効果か
	bool on_screen;	 // オブジェクトを動かしても、画面の位置で置くか

	int flag() const { return on_screen ? ANCHOR_HANDLE::FLAG_SCREEN_POSITION : 0; }
};

void line(const Board& a, Point from, Point to) { a.handle.set_anchor_line(from.x, from.y, 0.0f, to.x, to.y, 0.0f, a.flag()); }

void circle(const Board& a, Point center, float radius) {
	constexpr int kSides = 32;
	for (int i = 0; i < kSides; i++) line(a, center + polar(360.0f * i / kSides, radius), center + polar(360.0f * (i + 1) / kSides, radius));
}

void box(const Board& a, Point center, float half_width, float half_height, float angle) {
	Point corner[4];
	for (int i = 0; i < 4; i++) corner[i] = center + polar(angle, i == 0 || i == 3 ? -half_width : half_width) + polar(angle + 90.0f, i < 2 ? -half_height : half_height);
	for (int i = 0; i < 4; i++) line(a, corner[i], corner[(i + 1) % 4]);
}

// k 番目の物（障害物は kFirstObstacle から、力の場は kFirstForce から）のアンカーを置く
struct Placer {
	const Board& board;
	int k;

	void move(Part part, Point p) const { board.handle.set_anchor_move_point(k * kParts + part, p.x, p.y, 0.0f, board.flag(), board.fluidize ? &on_move<ui::fluidize_effect> : &on_move<ui::fluid_effect>); }
	// center から degree の向きに length だけ離れた、小さい点
	void turn(Part part, Point center, float degree, float length) const {
		Turn t{ center, degree };
		const Point p = center + polar(degree, length);
		line(board, center, p);
		board.handle.set_anchor_move_point_param(k * kParts + part, p.x, p.y, 0.0f, ANCHOR_HANDLE::FLAG_SMALL_POINT | board.flag(), &t, sizeof(t), board.fluidize ? &on_turn<ui::fluidize_effect> : &on_turn<ui::fluid_effect>);
	}
};

float of(const FILTER_ITEM_TRACK* item) { return static_cast<float>(item->value); }

void place_source(const Placer& a, const ui::SourceItems& s, float half_x, float half_y) {
	const Point start{ of(s.x), of(s.y) };
	const float direction = of(s.direction);
	switch (s.kind->value) {
	case ui::kSourcePoint:
	case ui::kSourceCircle: {
		const float radius = of(s.size) * 0.5f;
		circle(a.board, start, radius);
		a.turn(kDirection, start, direction, radius + kArm);
		a.move(kStart, start);
		break;
	}
	case ui::kSourceLine: {
		const Point end{ of(s.x2), of(s.y2) };
		line(a.board, start, end);
		a.turn(kDirection, { (start.x + end.x) * 0.5f, (start.y + end.y) * 0.5f }, direction, of(s.size) * 0.5f + kArm);
		a.move(kStart, start);
		a.move(kEnd, end);
		break;
	}
	case ui::kSourceBox: {
		const float angle = of(s.angle), w = of(s.width) * 0.5f, h = of(s.height) * 0.5f;
		box(a.board, start, w, h, angle);
		// 四角の中を通る長さに合わせて、アンカーを外に出す
		const float c = std::abs(std::cos((direction - angle) / kDegree)), n = std::abs(std::sin((direction - angle) / kDegree));
		a.turn(kDirection, start, direction, std::min(c > 1e-3f ? w / c : 1e6f, n > 1e-3f ? h / n : 1e6f) + kArm);
		a.turn(kAngle, start, angle, w);
		a.move(kStart, start);
		break;
	}
	case ui::kSourceEdge: {
		const int edge = s.edge->value;
		const Point middle{ edge == ui::kEdgeLeft ? -half_x : edge == ui::kEdgeRight ? half_x : 0.0f, edge == ui::kEdgeTop ? -half_y : edge == ui::kEdgeBottom ? half_y : 0.0f };
		a.turn(kDirection, middle, direction, kArm);
		break;
	}
	default: break;
	}
}

void place_obstacle(const Placer& a, const ui::ObstacleItems& o) {
	const Point center{ of(o.x), of(o.y) };
	switch (o.kind->value) {
	case ui::kObstacleCircle:
		circle(a.board, center, of(o.size) * 0.5f);
		a.move(kStart, center);
		break;
	case ui::kObstacleBox: {
		const float w = of(o.width) * 0.5f;
		box(a.board, center, w, of(o.height) * 0.5f, of(o.angle));
		a.turn(kAngle, center, of(o.angle), w);
		a.move(kStart, center);
		break;
	}
	default: break;
	}
}

// 効く所の縁を描く。風の帯は、帯の両側の線と、吹く向き
void place_force(const Placer& a, const ui::ForceItems& f) {
	const Point center{ of(f.x), of(f.y) };
	const float radius = of(f.size) * 0.5f;
	if (f.kind->value == ui::kForceWind) {
		const float direction = of(f.direction);
		constexpr float kHalf = 300.0f;	 // 帯はどこまでも続くので、真ん中の近くだけを描く
		for (const float side : { -radius, radius }) {
			const Point middle = center + polar(direction + 90.0f, side);
			line(a.board, middle + polar(direction, -kHalf), middle + polar(direction, kHalf));
		}
		a.turn(kDirection, center, direction, radius + kArm);
	} else {
		circle(a.board, center, radius);
	}
	a.move(kStart, center);
}

} // namespace

void place(const FILTER_PROC_VIDEO& video, const ui::EffectItems& items, bool on_screen) {
	if (!video.anchor) return;
	const Board board{ *video.anchor, items.fluidize != nullptr, on_screen };
	const auto& ui = items.common;
	if (items.fluid)
		for (int k = 0; k < std::min(items.fluid->source_count->value, kMaxSources); k++) place_source({ board, k }, items.fluid->source[k], video.scene->width * 0.5f, video.scene->height * 0.5f);
	for (int k = 0; k < std::min(ui.obstacle_count->value, kMaxObstacles); k++) place_obstacle({ board, kFirstObstacle + k }, ui.obstacle[k]);
	for (int k = 0; k < std::min(ui.force_count->value, kMaxForces); k++) place_force({ board, kFirstForce + k }, ui.force[k]);
}

} // namespace f2d::anchors

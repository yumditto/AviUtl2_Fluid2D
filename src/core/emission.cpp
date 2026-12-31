#include "core/emission.h"

#include <algorithm>
#include <cmath>
#include <initializer_list>
#include <numbers>

#include "core/stepping.h"

namespace f2d {

namespace {

constexpr float kRadian = std::numbers::pi_v<float> / 180.0f;
constexpr double kNoiseSpeed = 2.0;	 // ムラの模様が、1秒に何回入れ替わるか
constexpr float kFar = 1e6f;		 // 画面の外の、十分に遠い所（px）

// 放射：縁から外へ radial の速さで吹き出すには、1秒にどれだけ膨らめばよいか（縁の長さ ÷ 面積）
float expansion(const SourceParams& s, const LayerSize& layer, float thinnest) {
	const float thick = std::max({ s.size, s.blur, thinnest }), band = std::max(s.blur, thinnest);
	switch (s.kind) {
	case SourceKind::Point: return s.radial * 4.0f / thick;
	case SourceKind::Line: return s.radial * 2.0f / thick;
	case SourceKind::Ring: return s.radial / band;	// 内側へは行き場がないので、外へだけ吹き出す
	case SourceKind::Box: return s.radial * (2.0f / std::max(s.width, band) + 2.0f / std::max(s.height, band));
	case SourceKind::Edge: return s.radial * 2.0f / band;
	case SourceKind::Layer: return s.radial * (2.0f / std::max(layer.width, band) + 2.0f / std::max(layer.height, band));	 // 絵を囲む四角とみなす
	default: return 0.0f;
	}
}

} // namespace

bool emits(const SourceParams& s, double from, double to) {
	constexpr double kSame = 1e-6;	// 計算の丸めで、ちょうどの時刻を落とさないため
	from += kSame;
	to += kSame;
	const double start = s.start, end = s.end;
	if (s.timing != Timing::Once && end > 0.0 && from >= end) return false;
	switch (s.timing) {
	case Timing::Always: return start <= 0.0 || to >= start;  // 始まりから出すなら、始まる前の計算でも出す
	case Timing::Once: return to >= start && from < start + s.length;
	default: {
		const double interval = std::max(static_cast<double>(s.interval), 0.01);
		const double count = std::floor((to - start) / interval);
		if (count < 0.0 && start > 0.0) return false;
		const double begin = start + count * interval;	// to より前の、いちばん近い始まり
		return from < begin + s.length && (end <= 0.0 || begin < end);
	}
	}
}

bool emits(const SimSetup& setup, const SourceParams& s, int frame) {
	const double time = make_stepping(setup).frame_time;
	return s.kind != SourceKind::None && emits(s, (frame - 1) * time, frame * time);
}

Emitters make_emitters(const SimSetup& setup, const Grid& grid, const FrameParams& params, int frame, int step, const LayerSizes& layers) {
	const Stepping t = make_stepping(setup, params);
	// 出す時刻は、始まりからの時間で決める。ムラの模様は、流れの時計で変わる（「速さ」を遅くすると、模様もゆっくりになる）
	const double part = t.frame_time / t.substeps, to = (frame - 1) * t.frame_time + (step + 1) * part, from = to - part;
	const double clock = frame * t.frame_time + params.clock - (t.substeps - step - 1) * t.dt;
	const float width = static_cast<float>(setup.width), height = static_cast<float>(setup.height);
	const float cell = static_cast<float>(grid.cell), per_second = static_cast<float>(1.0 / t.frame_time);
	// この回の始めと終わりに、フレームの終わりの位置まであとどれだけか
	const float left0 = 1.0f - static_cast<float>(step) / static_cast<float>(t.substeps), left1 = 1.0f - static_cast<float>(step + 1) / static_cast<float>(t.substeps);
	Emitters out;
	for (size_t k = 0; k < kMaxSources; k++) {
		const SourceParams& s = params.sources[k];
		const bool layer = s.kind == SourceKind::Layer;
		const LayerSize& size = layers[k];
		if (s.kind == SourceKind::None || (layer && size.half_x <= 0.0f)) continue;
		Emitter& e = out[k];
		e.kind = static_cast<int>(s.kind);
		e.active = emits(s, from, to) ? 1.0f : 0.0f;
		e.radius = s.size * 0.5f;
		e.blur = s.blur;
		const float x = width * 0.5f + s.x, y = height * 0.5f + s.y;
		e.ax = x - s.dx * left1;
		e.ay = y - s.dy * left1;
		e.ax0 = x - s.dx * left0;
		e.ay0 = y - s.dy * left0;
		e.move_ax = e.move_bx = s.dx * per_second * s.inherit;
		e.move_ay = e.move_by = s.dy * per_second * s.inherit;
		float reach = e.radius + s.blur * 0.5f;
		if (s.kind == SourceKind::Line) {
			const float x2 = width * 0.5f + s.x2, y2 = height * 0.5f + s.y2;
			e.bx = x2 - s.dx2 * left1;
			e.by = y2 - s.dy2 * left1;
			e.bx0 = x2 - s.dx2 * left0;
			e.by0 = y2 - s.dy2 * left0;
			e.move_bx = s.dx2 * per_second * s.inherit;
			e.move_by = s.dy2 * per_second * s.inherit;
		} else {
			e.bx = e.ax;
			e.by = e.ay;
			e.bx0 = e.ax0;
			e.by0 = e.ay0;
		}
		if (s.kind == SourceKind::Box) reach = std::hypot(s.width, s.height) * 0.5f + s.blur * 0.5f;
		if (layer) reach = std::hypot(size.half_x, size.half_y);
		reach += cell * 2.0f;  // 細い発生源は、升目の大きさまで太くするため
		e.left = std::min({ e.ax, e.bx, e.ax0, e.bx0 }) - reach;
		e.right = std::max({ e.ax, e.bx, e.ax0, e.bx0 }) + reach;
		e.top = std::min({ e.ay, e.by, e.ay0, e.by0 }) - reach;
		e.bottom = std::max({ e.ay, e.by, e.ay0, e.by0 }) + reach;
		if (layer) e.radius = size.color ? 1.0f : 0.0f;
		if (s.kind == SourceKind::Box || layer) {
			// 絵は、裏返しなら、大きさもマイナスにする
			e.bx = layer ? std::copysign(size.half_x, s.width) : s.width * 0.5f;
			e.by = layer ? std::copysign(size.half_y, s.height) : s.height * 0.5f;
			e.angle = (s.angle - s.dangle * left1) * kRadian;
			e.angle0 = (s.angle - s.dangle * left0) * kRadian;
			e.spin = s.dangle * kRadian * per_second * s.inherit;
		}
		if (s.kind == SourceKind::Edge) {
			// 辺の外側の全部と、内側へぼかしの幅まで。a は辺の上の点、b は内側への向き
			const float band = s.blur + cell * 2.0f;
			// つながる端では外側がないので、範囲を画面の中だけにする（1画面ずらして見るとき、反対側の外側に入らないように）
			const bool loop_x = grid.borders.left == Border::Loop, loop_y = grid.borders.top == Border::Loop;
			e.left = s.edge == Edge::Left && loop_x ? 0.0f : -kFar;
			e.right = s.edge == Edge::Right && loop_x ? width : kFar;
			e.top = s.edge == Edge::Top && loop_y ? 0.0f : -kFar;
			e.bottom = s.edge == Edge::Bottom && loop_y ? height : kFar;
			e.ax = e.ay = e.ax0 = e.ay0 = e.bx = e.by = e.move_ax = e.move_ay = e.move_bx = e.move_by = 0.0f;
			switch (s.edge) {
			case Edge::Bottom:
				e.ay = e.ay0 = height;
				e.by = -1.0f;
				e.top = height - band;
				break;
			case Edge::Top:
				e.by = 1.0f;
				e.bottom = band;
				break;
			case Edge::Left:
				e.bx = 1.0f;
				e.right = band;
				break;
			case Edge::Right:
				e.ax = e.ax0 = width;
				e.bx = -1.0f;
				e.left = width - band;
				break;
			}
		} else {
			// つながる端では、画面の外へ出た分を反対側へ戻す（±1画面分はシェーダーで見る）
			const auto wrap = [](Border border, float size, float& low, float& high, std::initializer_list<float*> others) {
				if (border != Border::Loop) return;
				const float shift = std::floor((low + high) * 0.5f / size) * size;
				low -= shift;
				high -= shift;
				for (float* v : others) *v -= shift;
			};
			const bool line = s.kind == SourceKind::Line;
			float unused = 0.0f;
			wrap(grid.borders.left, width, e.left, e.right, { &e.ax, &e.ax0, line ? &e.bx : &unused, line ? &e.bx0 : &unused });
			wrap(grid.borders.top, height, e.top, e.bottom, { &e.ay, &e.ay0, line ? &e.by : &unused, line ? &e.by0 : &unused });
		}
		e.smoke = s.smoke;
		e.heat = s.heat;
		e.expand = expansion(s, size, cell);
		e.noise = s.noise;
		e.noise_scale = 1.0f / std::max(s.noise_size, 1.0f);
		// 始まる前の計算の長さによらず、フレームの番号だけで決まる
		e.noise_time = static_cast<float>(clock * kNoiseSpeed);
		e.noise_seed = static_cast<float>(k);
		e.push_x = std::cos(s.direction * kRadian) * s.speed;
		e.push_y = std::sin(s.direction * kRadian) * s.speed;
	}
	return out;
}

} // namespace f2d

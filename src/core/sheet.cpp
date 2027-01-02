#include "core/sheet.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "core/motion.h"
#include "core/stepping.h"

namespace f2d {

namespace {

constexpr double kRadian = std::numbers::pi / 180.0;
constexpr double kMelt = 260.0;	 // 溶ける強さ100%のときの、いちばん速い所の落ちる速さ（px/秒）

float f(double v) { return static_cast<float>(v); }

// 元の位置との差
Sheet::Rows moved(const Affine& a) { return { { { f(a.xx - 1.0), f(a.xy), f(a.dx), 0.0f }, { f(a.yx), f(a.yy - 1.0), f(a.dy), 0.0f } } }; }

} // namespace

Affine Affine::operator*(const Affine& b) const {
	return { xx * b.xx + xy * b.yx, xx * b.xy + xy * b.yy, xx * b.dx + xy * b.dy + dx, yx * b.xx + yy * b.yx, yx * b.xy + yy * b.yy, yx * b.dx + yy * b.dy + dy };
}

Affine Affine::inverse() const {
	const double k = 1.0 / (xx * yy - xy * yx);
	Affine out{ yy * k, -xy * k, 0.0, -yx * k, xx * k, 0.0 };
	out.dx = -(out.xx * dx + out.xy * dy);
	out.dy = -(out.yx * dx + out.yy * dy);
	return out;
}

Affine placed(const Pose& p, double width, double height) {
	constexpr double kSmallest = 1e-3;
	const auto size = [](double v) { return std::abs(v) < kSmallest ? std::copysign(kSmallest, v) : v; };
	const double c = std::cos(p.angle * kRadian), s = std::sin(p.angle * kRadian), sx = size(p.scale_x), sy = size(p.scale_y);
	return { c * sx, -s * sy, width * 0.5 + p.x, s * sx, c * sy, height * 0.5 + p.y };
}

SourceParams sheet_source(const Pose& pose) {
	constexpr float kInherit = 0.5f;  // 絵の動きを、流れに伝える割合
	SourceParams s;
	s.kind = SourceKind::Layer;
	s.channel = Channel::Color;
	s.blur = s.heat = s.speed = s.noise = 0.0f;
	s.inherit = kInherit;
	s.x = pose.x;
	s.y = pose.y;
	s.width = pose.scale_x;
	s.height = pose.scale_y;
	s.angle = pose.angle;
	return s;
}

int area_around(int size, int margin) {
	constexpr int kUnit = 64, kMost = 16320;  // GPUの画像は16384まで
	return std::min((size + 2 * margin + kUnit - 1) / kUnit * kUnit, kMost);
}

Sheet make_sheet(const SimSetup& setup, const FrameParams& p, int frame, int step, const std::array<float, 2>& half) {
	const Stepping t = make_stepping(setup, p);
	const Pose &a = p.sheet.from, &b = p.sheet.pose;
	// フレームの中では、まっすぐ動くとみなす。飛び移ったときは、最初の回で移る
	const auto at = [&](int i) {
		if (i == 0) return a;
		if (i == t.substeps || p.sheet.leap) return b;
		const auto mix = [part = static_cast<double>(i) / t.substeps](float from, float to) { return f(std::lerp(static_cast<double>(from), static_cast<double>(to), part)); };
		return Pose{ mix(a.x, b.x), mix(a.y, b.y), mix(a.scale_x, b.scale_x), mix(a.scale_y, b.scale_y), mix(a.angle, b.angle) };
	};
	const Pose begin = at(step), end = at(step + 1);
	Sheet s;
	if (begin != end) {
		const Affine first = placed(begin, setup.width, setup.height), last = placed(end, setup.width, setup.height);
		s.carry = moved(last * first.inverse());
		s.carry_back = moved(first * last.inverse());
		s.flags |= Sheet::kMoving;
		if (p.sheet.leap) s.flags |= Sheet::kLeap;
	}
	s.way_x = f(-std::cos(p.up * kRadian));
	s.way_y = f(-std::sin(p.up * kRadian));
	s.melt = f(p.sheet.melt * kMelt);
	s.time = p.speed > 0.0 ? f(t.dt) : 0.0f;
	s.spread = f(2.0 * diffusion_of(p) * s.time);
	s.center_x = f(setup.width * 0.5 + begin.x);
	s.center_y = f(setup.height * 0.5 + begin.y);
	s.cos = f(std::cos(begin.angle * kRadian));
	s.sin = f(std::sin(begin.angle * kRadian));
	s.half_x = std::copysign(half[0], begin.scale_x);
	s.half_y = std::copysign(half[1], begin.scale_y);
	s.drip_time = f((frame - setup.begin) * t.frame_time + p.clock - (t.substeps - step - 1) * t.dt);
	return s;
}

} // namespace f2d

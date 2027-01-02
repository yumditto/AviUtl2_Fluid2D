#include "core/motion.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include "core/stepping.h"

namespace f2d {

namespace {

constexpr double kRadian = std::numbers::pi / 180.0;
// 上がる力100%・熱100%と、重さ100%・煙100%のときの加速（px/秒²）。1920×1080の初期値（渦と乱れも入る）で、約3秒で画面の上に届く
constexpr double kBuoyancy = 4000.0;
constexpr double kSwirl = 60.0;		  // 渦100のときの、渦を強める力（px/秒）
constexpr double kStir = 5000.0;	  // 乱れ100のときの加速（px/秒²）
constexpr double kFlow = 600.0;	  // 「流体化」の、流れる強さ100%のときの加速（px/秒²）
constexpr double kMapStir = 0.2;	  // 「流体化」での、乱れの効き方。絵は煙のように上がりも消えもしないので、同じ強さでは、すぐに散ってしまう
constexpr double kViscosity = 5000.0;  // 粘り100のときの動粘性率（px²/秒）
constexpr double kThick = 200.0;	   // 「流体化」で溶けた物の動粘性率（px²/秒）
constexpr double kDiffusion = 2000.0;  // 広がり100のときの拡散係数（px²/秒）
constexpr double kField = 500.0;	   // 力の場の強さ100%のときの、流れの速さ（px/秒）

float f(double v) { return static_cast<float>(v); }

Field make_field(const SimSetup& setup, const Grid& grid, const ForceParams& p) {
	Field field;
	if (p.kind == ForceKind::None) return field;
	const bool flat = p.kind == ForceKind::Pull || p.kind == ForceKind::Push;
	const double reach = std::max(p.size * 0.5, grid.cell), edge = std::max(reach * std::clamp(static_cast<double>(p.blur), 0.0, 1.0), std::min(grid.cell, reach));
	// 縁が薄くなる幅を変えても、いちばん速い所（押し出しと引き寄せは縁）の速さが同じになるようにする
	constexpr int kParts = 256;
	double sum = 0.0, most = 0.0;  // 濃さ×半径の、真ん中から縁までの合計と、いちばん大きい値。半径は、縁を1とする
	for (int i = 0; i < kParts; i++) {
		const double r = (i + 0.5) / kParts, t = std::clamp((r - 1.0) * reach / edge + 1.0, 0.0, 1.0), here = (1.0 - t * t * (3.0 - 2.0 * t)) * r;
		sum += here / kParts;
		most = std::max(most, here);
	}
	double power = p.strength * kField;
	if (flat) power *= (p.kind == ForceKind::Pull ? -1.0 : 1.0) / (sum * reach);
	if (p.kind == ForceKind::Swirl) power /= most;
	field.x = f(p.x + setup.width * 0.5);
	field.y = f(p.y + setup.height * 0.5);
	field.way_x = f(std::cos(p.direction * kRadian));
	field.way_y = f(std::sin(p.direction * kRadian));
	field.reach = f(reach);
	field.edge = f(edge);
	field.power = f(power);
	field.kind = static_cast<int>(flat ? ForceKind::Push : p.kind);
	return field;
}

} // namespace

std::array<float, 2> wind_of(const FrameParams& p) { return { f(p.wind * std::cos(p.wind_direction * kRadian)), f(p.wind * std::sin(p.wind_direction * kRadian)) }; }

// 弱い所を細かく選べるように、2乗にする
// 「流体化」の溶けた物は、はじめから少し粘る
double viscosity_of(const FrameParams& p) { return kViscosity * p.viscosity * p.viscosity + (p.sheet.melt > 0.0f ? kThick : 0.0); }
double diffusion_of(const FrameParams& p) { return kDiffusion * p.diffusion * p.diffusion; }

Motion make_motion(const SimSetup& setup, const Grid& grid, const FrameParams& p, int frame, int step) {
	const Stepping t = make_stepping(setup, p);
	const double up_x = std::cos(p.up * kRadian), up_y = std::sin(p.up * kRadian);
	Motion m;
	m.lift_x = f(up_x * p.buoyancy * kBuoyancy);
	m.lift_y = f(up_y * p.buoyancy * kBuoyancy);
	m.sink_x = f(-up_x * p.weight * kBuoyancy);
	m.sink_y = f(-up_y * p.weight * kBuoyancy);
	if (frame > 0 && step == 0) {  // 風はフレームごとに変わるので、最初の1回で全部の空気を変える
		m.gust_x = f(p.gust_x);
		m.gust_y = f(p.gust_y);
	}
	m.swirl = f(p.swirl * kSwirl);
	m.stir = f(p.turbulence * kStir * (setup.sheet() ? kMapStir : 1.0) + p.sheet.flow * kFlow);
	const double size = std::max(p.turb_size, 1.0);
	m.scale_x = m.scale_y = f(1.0 / size);
	m.center_x = f(setup.width * 0.5);
	m.center_y = f(setup.height * 0.5);
	// つながる端では、模様の数を整数にして、端をまたいでもつながるようにする
	const auto loop = [&](Border border, double length, float& scale, int& around) {
		if (border != Border::Loop) return;
		around = std::max(static_cast<int>(std::lround(length / size)), 1);
		scale = f(around / length);
	};
	loop(grid.borders.left, setup.width, m.scale_x, m.around_x);
	loop(grid.borders.top, setup.height, m.scale_y, m.around_y);
	m.time = f(frame * t.frame_time + p.turb_clock - (t.substeps - step - 1) * t.dt * p.turb_change);
	m.detail = f(p.turb_detail);
	m.seed = static_cast<uint32_t>(std::lround(p.turb_seed));
	m.inside = p.turb_inside ? 1.0f : 0.0f;
	for (size_t k = 0; k < kMaxForces; k++) {
		m.fields[k] = make_field(setup, grid, p.forces[k]);
		if (m.fields[k].kind == static_cast<int>(ForceKind::Push) && m.fields[k].power > 0.0f) m.pushing = 1;
	}
	return m;
}

Blur make_blur(double strength, double time, double cell, bool vertical) {
	constexpr double kWidest = 330.0;  // これより広いと、kMost 個先まででは足りない
	Blur b;
	b.way_x = vertical ? 0 : 1;
	b.way_y = vertical ? 1 : 0;
	const double spread = std::min(2.0 * strength * time / (cell * cell), kWidest);	 // 広がったあとの、散らばりの2乗
	// 割合は e^-spread I_n(spread)（I は変形ベッセル関数）。遠い方から、隣り合う3つの関係で求める
	std::vector<double> v(static_cast<size_t>(Blur::kMost) * 3, 0.0);
	v[v.size() - 2] = 1e-200;
	for (size_t n = v.size() - 2; n > 0; n--) {
		v[n - 1] = v[n + 1] + 2.0 * static_cast<double>(n) / std::max(spread, 1e-9) * v[n];
		if (v[n - 1] > 1e200)
			for (double& x : v) x *= 1e-200;
	}
	double sum = v[0];
	for (size_t n = 1; n < v.size(); n++) sum += 2.0 * v[n];
	double left = 1.0 - v[0] / sum;	 // まだ数えていない割合
	while (b.radius < Blur::kMost && left > 1e-5) left -= 2.0 * v[static_cast<size_t>(++b.radius)] / sum;
	for (int n = 0; n <= b.radius; n++) b.weights[static_cast<size_t>(n)] = f(v[static_cast<size_t>(n)] / sum / (1.0 - left));
	return b;
}

} // namespace f2d

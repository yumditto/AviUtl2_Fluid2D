#include "core/stepping.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace f2d {

namespace {

constexpr double kLongestStep = 1.0 / 120.0;  // 自動のときの、1回の時間の上限（秒）。1/60 では、速い流れの煙の縁に細かいギザギザが出た
constexpr int kMostExtra = 2;				  // 発生源や障害物や風が速いとき、多くても何倍に分けるか

// 自動のとき、time 秒を何回に分けるか。59.94fps や 29.97fps を、60fps や 30fps と同じ数に分けるため、わずかな超えは見逃す
int enough_for(double time) { return std::max(static_cast<int>(std::ceil(time / kLongestStep - 0.02)), 1); }

// 発生源の動きがなめらかな流れになるには、このフレームを何回に分ければよいか
// 1回に自分の太さの3分の1より大きく動くと、流れが1回ごとの塊になって、煙の縁がくしの歯のようになる
int needed_by(const SourceParams& s, double cell) {
	double moved = std::hypot(s.dx, s.dy), thick = s.size;
	switch (s.kind) {
	case SourceKind::Point: break;
	case SourceKind::Line: moved = std::max(moved, std::hypot(static_cast<double>(s.dx2), static_cast<double>(s.dy2))); break;
	case SourceKind::Ring: thick = s.blur; break;
	case SourceKind::Box:
		moved += std::abs(s.dangle) * std::numbers::pi / 180.0 * std::max(s.width, s.height) * 0.5;
		thick = std::min(s.width, s.height);
		break;
	case SourceKind::Layer: thick = 40.0; break;  // 絵の中の、細い所の太さは分からないので、このくらいとみなす
	default: return 1;
	}
	return static_cast<int>(std::ceil(std::min(moved / (std::max(thick, cell * 3.0) / 3.0), 1000.0)));
}

// 障害物は、1回に升目2つより大きく動くと、よけきれなかった煙が中に残る
int needed_by(const ObstacleParams& o, double cell) {
	if (o.kind == ObstacleKind::None) return 1;
	const bool layer = o.kind == ObstacleKind::Layer;  // 絵の大きさは分からないので、このくらいとみなす
	const double reach = o.kind == ObstacleKind::Circle ? 0.0 : layer ? 200.0 : std::max(o.width, o.height) * 0.5;
	const double moved = std::hypot(o.dx, o.dy) + std::abs(o.dangle) * std::numbers::pi / 180.0 * reach + std::max(std::abs(o.dwidth), std::abs(o.dheight)) * (layer ? 200.0 : 0.5);
	return static_cast<int>(std::ceil(std::min(moved / (cell * 2.0), 1000.0)));
}

// 「高品質」は、2回を1組にして計算する
int paired(const SimSetup& p, int substeps) { return p.fine ? (substeps + 1) / 2 * 2 : substeps; }

// 風は、1回に升目3つより大きく吹くと、発生源を通り過ぎるときの力が1回ごとの塊になる（発生源が速く動くときと同じ）
int needed_by_wind(double wind, double time, double cell) { return static_cast<int>(std::ceil(std::min(std::abs(wind) * time / (cell * 3.0), 1000.0))); }

} // namespace

Stepping make_stepping(const SimSetup& p) {
	Stepping s;
	s.frame_time = static_cast<double>(std::max(p.scale, 1)) / std::max(p.rate, 1);
	s.substeps = paired(p, p.substeps > 0 ? p.substeps : enough_for(s.frame_time));
	s.flow_time = s.frame_time;
	s.dt = s.flow_time / s.substeps;
	s.preroll = p.sheet() ? -p.begin : static_cast<int>(std::lround(std::max(p.preroll, 0.0) / s.frame_time));
	return s;
}

Stepping make_stepping(const SimSetup& p, const FrameParams& frame) {
	Stepping s = make_stepping(p);
	s.flow_time = s.frame_time * std::max(frame.speed, 0.0);
	s.dt = s.flow_time / s.substeps;
	if (p.substeps > 0) return s;
	const int least = enough_for(s.flow_time), most = std::max(s.substeps, least) * kMostExtra;
	int needed = std::max(least, needed_by_wind(frame.wind, s.flow_time, p.cell));
	for (const SourceParams& source : frame.sources) needed = std::max(needed, needed_by(source, p.cell));
	for (const ObstacleParams& obstacle : frame.obstacles) needed = std::max(needed, needed_by(obstacle, p.cell));
	s.substeps = paired(p, std::min(needed, most));
	s.dt = s.flow_time / s.substeps;
	return s;
}

double keep_ratio(double seconds, double time) { return seconds > 0.0 ? std::pow(0.01, time / seconds) : 1.0; }

} // namespace f2d

#include "core/stepping.h"

#include <algorithm>
#include <cmath>

namespace f2d {

namespace {
constexpr double kLongestStep = 1.0 / 60.0;	 // 自動のときの、1回の時間の上限（秒）
} // namespace

Stepping make_stepping(const SimParams& p) {
	Stepping s;
	s.frame_time = static_cast<double>(std::max(p.scale, 1)) / std::max(p.rate, 1);
	// 59.94fps や 29.97fps を、60fps や 30fps と同じ数に分けるため、わずかな超えは見逃す
	s.substeps = p.substeps > 0 ? p.substeps : std::max(static_cast<int>(std::ceil(s.frame_time / kLongestStep - 0.01)), 1);
	s.dt = s.frame_time / s.substeps;
	s.preroll = static_cast<int>(std::lround(std::max(p.preroll, 0.0) / s.frame_time));
	return s;
}

double keep_ratio(double seconds, double time) { return seconds > 0.0 ? std::pow(0.01, time / seconds) : 1.0; }

} // namespace f2d

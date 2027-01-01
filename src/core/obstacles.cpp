#include "core/obstacles.h"

#include <algorithm>
#include <cmath>
#include <numbers>

#include "core/stepping.h"

namespace f2d {

Solids make_solids(const SimSetup& setup, const Grid& grid, const FrameParams& params, int step, const ShapeSizes& shapes) {
	constexpr float kRadian = std::numbers::pi_v<float> / 180.0f;
	const Stepping t = make_stepping(setup, params);
	// 流れの時計で測った速さにする。「速さ」を遅くしても、障害物は画面で見える速さで煙を押す
	// ただし、とても遅いときは4倍まで（あとで「速さ」を戻したとき、押された流れが突風になるため）
	const float per_second = static_cast<float>(1.0 / (t.frame_time * std::max(params.speed, 0.25)));
	const float left = 1.0f - static_cast<float>(step + 1) / static_cast<float>(t.substeps);  // フレームの終わりまで、あとどれだけか
	// 升目より細い障害物は、流れを止められない。升目1つ半まで太くする（絵の形にはしない）
	const float thinnest = static_cast<float>(grid.cell) * 0.75f;
	Solids out;
	for (size_t k = 0; k < kMaxObstacles; k++) {
		const ObstacleParams& o = params.obstacles[k];
		const bool layer = o.kind == ObstacleKind::Layer;
		if (o.kind == ObstacleKind::None || (layer && shapes[k].half_x <= 0.0f)) continue;
		Solid& s = out[k];
		s.kind = static_cast<int>(o.kind);
		s.x = static_cast<float>(setup.width) * 0.5f + o.x - o.dx * left;
		s.y = static_cast<float>(setup.height) * 0.5f + o.y - o.dy * left;
		s.move_x = o.dx * per_second;
		s.move_y = o.dy * per_second;
		const float angle = (o.angle - o.dangle * left) * kRadian;
		s.cos = std::cos(angle);
		s.sin = std::sin(angle);
		s.spin = o.dangle * kRadian * per_second;
		s.grip = 1.0f - std::clamp(o.slip, 0.0f, 1.0f);
		const float width = o.width - o.dwidth * left, height = o.kind == ObstacleKind::Circle ? width : o.height - o.dheight * left;
		if (layer) {
			// 絵は、このフレームの大きさのまま使う。大きくなる速さだけを伝える
			s.half_x = std::copysign(shapes[k].half_x, o.width);
			s.half_y = std::copysign(shapes[k].half_y, o.height);
			s.columns = shapes[k].columns;
			s.rows = shapes[k].rows;
			s.side = o.invert ? -1.0f : 1.0f;
		} else {
			s.half_x = std::max(width * 0.5f, thinnest);
			s.half_y = std::max(height * 0.5f, thinnest);
		}
		const auto rate = [&](float change, float size) { return std::abs(size) > 1e-3f ? change / size * per_second : 0.0f; };
		s.grow_x = rate(o.dwidth, width);
		s.grow_y = o.kind == ObstacleKind::Circle ? s.grow_x : rate(o.dheight, height);
	}
	return out;
}

int count_of(const Solids& solids) {
	int count = 0;
	for (size_t k = 0; k < solids.size(); k++)
		if (solids[k].kind) count = static_cast<int>(k) + 1;
	return count;
}

} // namespace f2d

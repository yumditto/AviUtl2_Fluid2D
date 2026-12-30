// 平面の上の、ずらす・拡大・回すの組み合わせ（点 p は scale × 回転(angle) × p ＋ (x, y) に移る）
#pragma once
#include <cmath>
#include <numbers>

namespace f2d {

struct Placement {
	double x = 0.0, y = 0.0, scale = 1.0, angle = 0.0;	// angle は度。何周もする動きのため、360で丸めない

	// 向きと大きさだけを変える
	void turn(double& px, double& py) const {
		const double a = angle * std::numbers::pi / 180.0, c = std::cos(a) * scale, s = std::sin(a) * scale;
		const double qx = c * px - s * py;
		py = s * px + c * py;
		px = qx;
	}
	// inner のあとに、これを行う
	Placement operator*(const Placement& inner) const {
		Placement out{ inner.x, inner.y, scale * inner.scale, angle + inner.angle };
		turn(out.x, out.y);
		out.x += x;
		out.y += y;
		return out;
	}
	// 元に戻す動き。拡大率が0なら戻せないので、ずらすだけにする
	Placement inverse() const {
		Placement out{ -x, -y, scale != 0.0 ? 1.0 / scale : 1.0, -angle };
		out.turn(out.x, out.y);
		return out;
	}
};

} // namespace f2d

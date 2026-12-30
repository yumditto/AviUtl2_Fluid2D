#include "core/grid.h"

#include <algorithm>
#include <cmath>

namespace f2d {

namespace {

// 両側とも流れ出るとき、画面の左上をこの数の倍数にそろえる。煙の1画素が升目4つ分（2倍と1/2の組）でも、画素がずれない
constexpr int kAlign = 4;

// 縦か横の、どちらか一方
struct Axis {
	Border low, high;	// 左と右、または上と下
	int screen;			// 画面を覆う升目の数
	double size, cell;	// 画面の大きさと、升目の大きさ（px）

	Axis(int size_, double cell_, Border low_, Border high_)
		: low(low_), high(high_), screen(std::max(static_cast<int>(std::ceil(size_ / cell_)), 1)), size(size_), cell(cell_) {}

	int open_sides() const { return (low == Border::Open) + (high == Border::Open); }
	// いちばん粗い段の升目の数。つながる端では、市松模様が端をまたいでも交互になるように偶数にする
	int coarsest(int step) const {
		const int n = (screen + Grid::kMargin * open_sides() + step - 1) / step;
		return low == Border::Loop ? (n + 1) / 2 * 2 : n;
	}
	void decide(int step, int& n, double& real_cell, double& origin) const {
		n = coarsest(step) * step;
		real_cell = open_sides() ? cell : size / n;
		if (open_sides() == 2) origin = (n - screen) / 2 / kAlign * kAlign;
		else origin = low == Border::Open ? n - size / cell : 0.0;
	}
};

} // namespace

Grid make_grid(int width, int height, double cell, double texel, const Borders& b) {
	Grid g;
	g.cell = cell;
	g.borders = b;
	// どちらかの辺が「つながる」なら、向かいの辺もつながる
	if (b.left == Border::Loop || b.right == Border::Loop) g.borders.left = g.borders.right = Border::Loop;
	if (b.top == Border::Loop || b.bottom == Border::Loop) g.borders.top = g.borders.bottom = Border::Loop;
	const Axis x(width, cell, g.borders.left, g.borders.right), y(height, cell, g.borders.top, g.borders.bottom);
	int step = kAlign;
	g.levels = 3;
	while (std::max(x.coarsest(step), y.coarsest(step)) > Grid::kCoarsest) {
		step *= 2;
		g.levels++;
	}
	x.decide(step, g.nx, g.cell_x, g.left);
	y.decide(step, g.ny, g.cell_y, g.top);
	const double ratio = cell / texel;
	g.smoke_x = static_cast<int>(std::lround(g.nx * ratio));
	g.smoke_y = static_cast<int>(std::lround(g.ny * ratio));
	g.texel_x = g.cell_x / ratio;
	g.texel_y = g.cell_y / ratio;
	return g;
}

} // namespace f2d

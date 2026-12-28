#include "core/grid.h"

#include <algorithm>
#include <cmath>

namespace f2d {

namespace {
// 升目の数と画面の左上を、この数の倍数にそろえる。煙の1画素が升目4つ分（2倍と1/2の組）でも、画素がずれない
constexpr int kAlign = 4;
} // namespace

Grid make_grid(int width, int height, double cell, double texel) {
	const int screen_x = std::max(static_cast<int>(std::ceil(width / cell)), 1);
	const int screen_y = std::max(static_cast<int>(std::ceil(height / cell)), 1);
	const int need_x = screen_x + Grid::kMargin * 2, need_y = screen_y + Grid::kMargin * 2;
	Grid g;
	g.cell = cell;
	int step = kAlign;
	g.levels = 3;
	const auto count = [&step](int n) { return (n + step - 1) / step; };
	while (count(std::max(need_x, need_y)) > Grid::kCoarsest) {
		step *= 2;
		g.levels++;
	}
	g.nx = count(need_x) * step;
	g.ny = count(need_y) * step;
	g.left = (g.nx - screen_x) / 2 / kAlign * kAlign;
	g.top = (g.ny - screen_y) / 2 / kAlign * kAlign;
	g.texel = texel;
	g.smoke_x = static_cast<int>(std::lround(g.nx * cell / texel));
	g.smoke_y = static_cast<int>(std::lround(g.ny * cell / texel));
	return g;
}

} // namespace f2d

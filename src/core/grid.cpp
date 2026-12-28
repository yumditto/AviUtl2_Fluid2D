#include "core/grid.h"

#include <algorithm>
#include <cmath>

namespace f2d {

Grid make_grid(int width, int height, double cell) {
	const int screen_x = std::max(static_cast<int>(std::ceil(width / cell)), 1);
	const int screen_y = std::max(static_cast<int>(std::ceil(height / cell)), 1);
	const int need_x = screen_x + Grid::kMargin * 2, need_y = screen_y + Grid::kMargin * 2;
	Grid g;
	g.cell = cell;
	int step = 2;
	g.levels = 2;
	const auto count = [&step](int n) { return (n + step - 1) / step; };
	while (count(std::max(need_x, need_y)) > Grid::kCoarsest) {
		step *= 2;
		g.levels++;
	}
	g.nx = count(need_x) * step;
	g.ny = count(need_y) * step;
	g.left = (g.nx - screen_x) / 2;
	g.top = (g.ny - screen_y) / 2;
	return g;
}

} // namespace f2d

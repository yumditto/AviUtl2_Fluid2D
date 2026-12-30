#include "sim/multigrid.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <utility>

#include "shaders/mg_coarse_cs.h"
#include "shaders/mg_prolong_cs.h"
#include "shaders/mg_restrict_cs.h"
#include "shaders/mg_smooth_cs.h"

namespace f2d::sim {

namespace {

constexpr int kSmooth = 2;	// 段を移る前と後に、升目の全部を直す回数

// 行き過ぎさせて早く解くときの、いちばん良い割合（SOR法）。いちばんゆっくり消える波の長さで決まる
float best_relax(int nx, int ny, const Borders& b) {
	const auto wave = [](int n, Border low, Border high) {
		const bool both = (low == Border::Open) == (high == Border::Open);
		return std::cos(std::numbers::pi * (low == Border::Loop ? 2.0 : both ? 1.0 : 0.5) / std::max(n, 2));
	};
	const double x = wave(nx, b.left, b.right), y = wave(ny, b.top, b.bottom);
	// 両側とも閉じている向きには、消えない波（どこも同じ値）がある
	const bool closed_x = b.left != Border::Open && b.right != Border::Open, closed_y = b.top != Border::Open && b.bottom != Border::Open;
	const double r = 0.5 * (closed_x && closed_y ? 1.0 + std::max(x, y) : (closed_x ? 1.0 : x) + (closed_y ? 1.0 : y));
	return static_cast<float>(2.0 / (1.0 + std::sqrt(std::max(1.0 - r * r, 0.0))));
}

// いちばん粗い段で、全部の升目を直す回数。誤差が約200分の1になるまで（閉じた画面ほど、伝わるのに回数が要る）
uint32_t rounds_of(float relax) { return static_cast<uint32_t>(std::clamp(std::log(0.005f) / std::log(relax - 1.0f), 24.0f, 120.0f)); }

} // namespace

bool Multigrid::prepare(Device& device, const Grid& grid, std::wstring& error) {
	std::vector<Level> levels(static_cast<size_t>(grid.levels));
	int nx = grid.nx, ny = grid.ny;
	for (auto& level : levels) {
		if (!device.create_texture(static_cast<UINT>(nx), static_cast<UINT>(ny), DXGI_FORMAT_R32_FLOAT, level.pressure, error)) return false;
		if (!device.create_texture(static_cast<UINT>(nx), static_cast<UINT>(ny), DXGI_FORMAT_R32_FLOAT, level.right, error)) return false;
		for (uint32_t color = 0; color < 2; color++) {
			const Borders& b = grid.borders;
			const auto share = [&](double cell) { return static_cast<float>((grid.cell / cell) * (grid.cell / cell)); };
			const struct {
				int32_t size[2];
				uint32_t color;
				float relax;
				float share[2];
				Border low[2], high[2];
				uint32_t closed, rounds;
			} c = { { nx, ny }, color, best_relax(nx, ny, b), { share(grid.cell_x), share(grid.cell_y) }, { b.left, b.top }, { b.right, b.bottom },
					b.left != Border::Open && b.right != Border::Open && b.top != Border::Open && b.bottom != Border::Open, rounds_of(best_relax(nx, ny, b)) };
			static_assert(sizeof(c) == 48);
			if (!device.create_constants(&c, sizeof(c), level.constants[color], error)) return false;
		}
		nx /= 2;
		ny /= 2;
	}
	levels_ = std::move(levels);
	return device.create_compute(g_mg_smooth_cs, sizeof(g_mg_smooth_cs), smooth_, error) &&
		   device.create_compute(g_mg_restrict_cs, sizeof(g_mg_restrict_cs), restrict_, error) &&
		   device.create_compute(g_mg_prolong_cs, sizeof(g_mg_prolong_cs), prolong_, error) &&
		   device.create_compute(g_mg_coarse_cs, sizeof(g_mg_coarse_cs), coarse_, error);
}

void Multigrid::smooth(Device& device, const Level& level) const {
	const auto& p = level.pressure;
	for (int i = 0; i < kSmooth * 2; i++)
		run(device, { smooth_.Get(), { level.constants[i % 2].Get() }, { level.right.srv.Get() }, p.uav.Get(), groups_of(p.width / 2), groups_of(p.height) });
}

void Multigrid::solve(Device& device, int cycles) {
	const float zero[4] = {};
	device.context()->ClearUnorderedAccessViewFloat(levels_.front().pressure.uav.Get(), zero);
	for (int cycle = 0; cycle < cycles; cycle++) {
		for (size_t i = 0; i + 1 < levels_.size(); i++) {
			const Level& fine = levels_[i];
			const Level& coarse = levels_[i + 1];
			smooth(device, fine);
			run(device, { restrict_.Get(), { fine.constants[0].Get() }, { fine.right.srv.Get(), fine.pressure.srv.Get() }, coarse.right.uav.Get(),
						  groups_of(coarse.right.width), groups_of(coarse.right.height) });
			device.context()->ClearUnorderedAccessViewFloat(coarse.pressure.uav.Get(), zero);
		}
		const Level& last = levels_.back();
		run(device, { coarse_.Get(), { last.constants[0].Get() }, { last.right.srv.Get() }, last.pressure.uav.Get(), 1, 1 });
		for (size_t i = levels_.size() - 1; i-- > 0;) {
			const Level& fine = levels_[i];
			run(device, { prolong_.Get(), { fine.constants[0].Get() }, { levels_[i + 1].pressure.srv.Get() }, fine.pressure.uav.Get(),
						  groups_of(fine.pressure.width), groups_of(fine.pressure.height) });
			smooth(device, fine);
		}
	}
}

} // namespace f2d::sim

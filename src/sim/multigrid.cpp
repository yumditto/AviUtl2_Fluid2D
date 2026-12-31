#include "sim/multigrid.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <utility>

#include "shaders/mg_coarse_cs.h"
#include "shaders/mg_coarse_solid_cs.h"
#include "shaders/mg_coarse_split_cs.h"
#include "shaders/mg_group_solid_cs.h"
#include "shaders/mg_group_split_cs.h"
#include "shaders/mg_link_solid_cs.h"
#include "shaders/mg_link_split_cs.h"
#include "shaders/mg_part_solid_cs.h"
#include "shaders/mg_part_split_cs.h"
#include "shaders/mg_prolong_cs.h"
#include "shaders/mg_prolong_solid_cs.h"
#include "shaders/mg_prolong_split_cs.h"
#include "shaders/mg_restrict_cs.h"
#include "shaders/mg_restrict_solid_cs.h"
#include "shaders/mg_restrict_split_cs.h"
#include "shaders/mg_smooth_cs.h"
#include "shaders/mg_smooth_solid_cs.h"
#include "shaders/mg_smooth_split_cs.h"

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
	for (size_t i = 0; i < levels.size(); i++) {
		Level& level = levels[i];
		const bool split = grid.solid && i > 0;
		level.nx = static_cast<UINT>(nx);
		level.ny = static_cast<UINT>(ny);
		const auto create = [&](UINT width, UINT height, DXGI_FORMAT format, Device::Texture& out) { return device.create_texture(width, height, format, out, error); };
		const UINT width = split ? level.nx * 2 + 2 : level.nx;	 // 粗い段は、圧力を2つずつ横に並べる
		if (!create(width, level.ny, DXGI_FORMAT_R32_FLOAT, level.pressure) || !create(width, level.ny, DXGI_FORMAT_R32_FLOAT, level.right)) return false;
		if (grid.solid && !split && !create(level.nx + 1, level.ny + 1, DXGI_FORMAT_R16G16_FLOAT, level.open)) return false;
		if (split && (!create(level.nx + 1, level.ny + 1, DXGI_FORMAT_R16G16B16A16_FLOAT, level.across) || !create(level.nx + 1, level.ny + 1, DXGI_FORMAT_R16G16B16A16_FLOAT, level.down)))
			return false;
		if (grid.solid && i + 1 < levels.size() && (!create(width, level.ny, DXGI_FORMAT_R8_SINT, level.groups) || !create(width, level.ny, DXGI_FORMAT_R8_SINT, level.parts))) return false;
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
	solid_ = grid.solid;
	const auto make = [&](const auto& code, ComPtr<ID3D11ComputeShader>& out) { return device.create_compute(code, sizeof(code), out, error); };
	if (!solid_) return make(g_mg_smooth_cs, first_.smooth) && make(g_mg_restrict_cs, first_.restrict) && make(g_mg_prolong_cs, first_.prolong) && make(g_mg_coarse_cs, first_.coarse);
	return make(g_mg_smooth_solid_cs, first_.smooth) && make(g_mg_restrict_solid_cs, first_.restrict) && make(g_mg_prolong_solid_cs, first_.prolong) && make(g_mg_coarse_solid_cs, first_.coarse) &&
		   make(g_mg_group_solid_cs, first_.group) && make(g_mg_part_solid_cs, first_.part) && make(g_mg_link_solid_cs, first_.link) && make(g_mg_smooth_split_cs, split_.smooth) &&
		   make(g_mg_restrict_split_cs, split_.restrict) && make(g_mg_prolong_split_cs, split_.prolong) && make(g_mg_coarse_split_cs, split_.coarse) && make(g_mg_group_split_cs, split_.group) && make(g_mg_part_split_cs, split_.part) &&
		   make(g_mg_link_split_cs, split_.link);
}

// 障害物の縁の、辺の通りやすさを渡す
void Multigrid::set_openness(Dispatch& d, const Level& level) {
	d.inputs[3] = level.across.srv ? level.across.srv.Get() : level.open.srv.Get();
	d.pictures[0] = level.down.srv.Get();
}

void Multigrid::spread_open(Device& device) {
	for (size_t i = 0; i + 1 < levels_.size(); i++) {
		const Level &fine = levels_[i], &coarse = levels_[i + 1];
		const Shaders& shaders = shaders_for(fine);
		Dispatch d = { shaders.group.Get(), { fine.constants[0].Get() }, {}, fine.groups.uav.Get(), groups_of(coarse.nx), groups_of(coarse.ny) };
		set_openness(d, fine);
		run(device, d);
		d.shader = shaders.part.Get();
		d.inputs[2] = fine.groups.srv.Get();
		d.output = fine.parts.uav.Get();
		run(device, d);
		d.shader = shaders.link.Get();
		d.inputs[2] = fine.parts.srv.Get();
		d.output = coarse.across.uav.Get();
		d.output2 = coarse.down.uav.Get();
		d.groups_x = groups_of(coarse.nx + 1);
		d.groups_y = groups_of(coarse.ny + 1);
		run(device, d);
	}
}

void Multigrid::smooth(Device& device, const Level& level) const {
	Dispatch d = { shaders_for(level).smooth.Get(), {}, { level.right.srv.Get() }, level.pressure.uav.Get(), groups_of(level.nx / 2), groups_of(level.ny) };
	set_openness(d, level);
	for (int i = 0; i < kSmooth * 2; i++) {
		d.constants[0] = level.constants[i % 2].Get();
		run(device, d);
	}
}

void Multigrid::solve(Device& device, int cycles) {
	const float zero[4] = {};
	device.context()->ClearUnorderedAccessViewFloat(levels_.front().pressure.uav.Get(), zero);
	for (int cycle = 0; cycle < cycles; cycle++) {
		for (size_t i = 0; i + 1 < levels_.size(); i++) {
			const Level &fine = levels_[i], &coarse = levels_[i + 1];
			smooth(device, fine);
			Dispatch d = { shaders_for(fine).restrict.Get(), { fine.constants[0].Get() }, { fine.right.srv.Get(), fine.pressure.srv.Get(), fine.parts.srv.Get() }, coarse.right.uav.Get(), groups_of(coarse.nx), groups_of(coarse.ny) };
			set_openness(d, fine);
			run(device, d);
			device.context()->ClearUnorderedAccessViewFloat(coarse.pressure.uav.Get(), zero);
		}
		const Level& last = levels_.back();
		Dispatch d = { shaders_for(last).coarse.Get(), { last.constants[0].Get() }, { last.right.srv.Get() }, last.pressure.uav.Get(), 1, 1 };
		set_openness(d, last);
		run(device, d);
		for (size_t i = levels_.size() - 1; i-- > 0;) {
			const Level &fine = levels_[i], &coarse = levels_[i + 1];
			Dispatch up = { shaders_for(fine).prolong.Get(), { fine.constants[0].Get() }, { coarse.pressure.srv.Get(), nullptr, fine.parts.srv.Get() }, fine.pressure.uav.Get(), groups_of(fine.nx), groups_of(fine.ny) };
			up.pictures = { nullptr, nullptr, coarse.across.srv.Get(), coarse.down.srv.Get() };
			run(device, up);
			smooth(device, fine);
		}
	}
}

} // namespace f2d::sim

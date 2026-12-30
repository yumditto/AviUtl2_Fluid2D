#include "sim/solver.h"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

#include "shaders/advect_heat_cs.h"
#include "shaders/advect_smoke_cs.h"
#include "shaders/advect_tint_cs.h"
#include "shaders/advect_velocity_cs.h"
#include "shaders/correct_heat_cs.h"
#include "shaders/correct_velocity_cs.h"
#include "shaders/divergence_cs.h"
#include "shaders/emit_cs.h"
#include "shaders/force_cs.h"
#include "shaders/project_cs.h"

namespace f2d::sim {

namespace {

// 上がる力100%・熱100%のときの加速（px/秒²）。1920×1080の初期値で、約3秒で画面の上に届く
constexpr double kBuoyancy = 2500.0;

// fluid.hlsli の Step と同じ並び
struct StepConstants {
	int32_t cells[2];
	float cell[2];
	float origin[2];
	float texel[2];
	Border low[2], high[2];
	float slope[2];
	float size, dt;
	float buoyancy, heat_keep, smoke_keep, unused;
};
static_assert(sizeof(StepConstants) == 80);

UINT groups_x(const Device::Texture& t) { return groups_of(t.width); }
UINT groups_y(const Device::Texture& t) { return groups_of(t.height); }

using Place = Device::Place;

bool create_velocity(Device& device, const Grid& g, Device::Texture& out, std::wstring& error, Place place = Place::Vram) {
	return device.create_texture(static_cast<UINT>(g.nx + 1), static_cast<UINT>(g.ny + 1), DXGI_FORMAT_R32G32_FLOAT, out, error, place);
}
bool create_heat(Device& device, const Grid& g, Device::Texture& out, std::wstring& error, Place place = Place::Vram) {
	return device.create_texture(static_cast<UINT>(g.nx), static_cast<UINT>(g.ny), DXGI_FORMAT_R16G16_FLOAT, out, error, place);
}

bool create_smoke(Device& device, const Grid& g, Device::Texture& out, std::wstring& error, Place place = Place::Vram) {
	return device.create_texture(static_cast<UINT>(g.smoke_x), static_cast<UINT>(g.smoke_y), DXGI_FORMAT_R16G16B16A16_FLOAT, out, error, place);
}

} // namespace

bool FluidState::create(Device& device, const Grid& grid, std::wstring& error, Place place) {
	return create_velocity(device, grid, velocity, error, place) && create_heat(device, grid, heat, error, place) && create_smoke(device, grid, smoke, error, place) &&
		   (!grid.tint || create_smoke(device, grid, tint, error, place));
}

void FluidState::copy_from(Device& device, const FluidState& other) const {
	device.context()->CopyResource(velocity.texture.Get(), other.velocity.texture.Get());
	device.context()->CopyResource(heat.texture.Get(), other.heat.texture.Get());
	device.context()->CopyResource(smoke.texture.Get(), other.smoke.texture.Get());
	if (tint.texture) device.context()->CopyResource(tint.texture.Get(), other.tint.texture.Get());
}

size_t FluidState::bytes(const Grid& g) {
	const auto area = [](int w, int h) { return static_cast<size_t>(w) * static_cast<size_t>(h); };
	return area(g.nx + 1, g.ny + 1) * 8 + area(g.nx, g.ny) * 4 + area(g.smoke_x, g.smoke_y) * (g.tint ? 16 : 8);
}

void FluidState::clear(Device& device) const {
	const float zero[4] = {};
	device.context()->ClearUnorderedAccessViewFloat(velocity.uav.Get(), zero);
	device.context()->ClearUnorderedAccessViewFloat(heat.uav.Get(), zero);
	device.context()->ClearUnorderedAccessViewFloat(smoke.uav.Get(), zero);
	if (tint.uav) device.context()->ClearUnorderedAccessViewFloat(tint.uav.Get(), zero);
}

std::shared_ptr<Solver> Solver::share(Device& device, const Grid& grid, std::wstring& error) {
	static std::vector<std::weak_ptr<Solver>> all;	// 使う流体がなくなったら消える
	std::erase_if(all, [](const auto& s) { return s.expired(); });
	for (const auto& s : all)
		if (auto found = s.lock(); found && found->device_ == device.device() && found->grid_ == grid) return found;
	auto made = std::make_shared<Solver>();
	if (!made->prepare(device, grid, error)) return nullptr;
	all.push_back(made);
	return made;
}

bool Solver::prepare(Device& device, const Grid& grid, std::wstring& error) {
	device_ = device.device();
	for (auto& t : velocity_)
		if (!create_velocity(device, grid, t, error)) return false;
	for (auto& t : heat_)
		if (!create_heat(device, grid, t, error)) return false;
	if (!create_smoke(device, grid, smoke_, error) || (grid.tint && !create_smoke(device, grid, tint_, error))) return false;
	if (!multigrid_.prepare(device, grid, error)) return false;
	grid_ = grid;
	return device.create_compute(g_emit_cs, sizeof(g_emit_cs), emit_, error) && device.create_compute(g_force_cs, sizeof(g_force_cs), force_, error) &&
		   device.create_compute(g_divergence_cs, sizeof(g_divergence_cs), divergence_, error) &&
		   device.create_compute(g_project_cs, sizeof(g_project_cs), project_, error) &&
		   device.create_compute(g_advect_velocity_cs, sizeof(g_advect_velocity_cs), advect_velocity_, error) &&
		   device.create_compute(g_correct_velocity_cs, sizeof(g_correct_velocity_cs), correct_velocity_, error) &&
		   device.create_compute(g_advect_heat_cs, sizeof(g_advect_heat_cs), advect_heat_, error) &&
		   device.create_compute(g_correct_heat_cs, sizeof(g_correct_heat_cs), correct_heat_, error) &&
		   (grid.tint ? device.create_compute(g_advect_tint_cs, sizeof(g_advect_tint_cs), advect_smoke_, error)
					  : device.create_compute(g_advect_smoke_cs, sizeof(g_advect_smoke_cs), advect_smoke_, error));
}

bool Solver::use(Device& device, const SimSetup& setup, const FrameParams& p, int frame, Pictures* pictures, std::wstring& error) {
	Used asked{ setup, p, frame, {} };
	std::array<const Pictures::Picture*, kMaxSources> found{};
	for (size_t k = 0; k < kMaxSources; k++) {
		const SourceParams& s = p.sources[k];
		if (s.kind != SourceKind::Layer || !s.picture || !pictures) continue;
		found[k] = pictures->find(device, s.picture);
		if (found[k]) asked.pictures[k] = s.picture;
	}
	if (used_ == asked) return true;
	used_.reset();
	stepping_ = make_stepping(setup, p);
	const auto f = [](double v) { return static_cast<float>(v); };
	const Borders& b = grid_.borders;
	StepConstants c{};
	c.cells[0] = grid_.nx;
	c.cells[1] = grid_.ny;
	c.cell[0] = f(grid_.cell_x);
	c.cell[1] = f(grid_.cell_y);
	c.origin[0] = f(grid_.left);
	c.origin[1] = f(grid_.top);
	c.texel[0] = f(grid_.texel_x);
	c.texel[1] = f(grid_.texel_y);
	c.low[0] = b.left;
	c.low[1] = b.top;
	c.high[0] = b.right;
	c.high[1] = b.bottom;
	c.slope[0] = f(grid_.cell / grid_.cell_x);
	c.slope[1] = f(grid_.cell / grid_.cell_y);
	c.size = f(grid_.cell);
	c.dt = f(stepping_.dt);
	c.buoyancy = f(p.buoyancy * kBuoyancy);
	c.heat_keep = c.smoke_keep = 1.0f;
	if (!device.create_constants(&c, sizeof(c), step_constants_, error)) return false;
	c.heat_keep = f(keep_ratio(p.cooling, stepping_.frame_time));
	c.smoke_keep = f(keep_ratio(p.fade, stepping_.frame_time));
	if (!device.create_constants(&c, sizeof(c), last_constants_, error)) return false;
	LayerSizes layers;
	for (size_t k = 0; k < kMaxSources; k++) {
		if (!found[k]) continue;
		const SourceParams& s = p.sources[k];
		if (!stamps_[k].make(device, s.picture, *found[k], s.width, s.height, s.blur, std::max(setup.texel, 0.5), error)) return false;
		const Stamp::Size& size = stamps_[k].size();
		layers[k] = { size.width, size.height, size.half_x, size.half_y, found[k]->channel == Channel::Color };
	}
	sources_.resize(static_cast<size_t>(stepping_.substeps));
	for (int i = 0; i < stepping_.substeps; i++) {
		const Emitters emitters = make_emitters(setup, grid_, p, frame, i, layers);
		if (!device.create_constants(emitters.data(), sizeof(emitters), sources_[static_cast<size_t>(i)], error)) return false;
	}
	used_ = std::move(asked);
	return true;
}

std::array<ID3D11ShaderResourceView*, kMaxSources> Solver::pictures() const {
	std::array<ID3D11ShaderResourceView*, kMaxSources> out{};
	for (size_t k = 0; used_ && k < kMaxSources; k++)
		if (used_->pictures[k]) out[k] = stamps_[k].view();
	return out;
}

// 発生源の熱と、上がる力・勢いを足す：state → heat_[0]、velocity_[0]
void Solver::add_forces(Device& device, const FluidState& state, ID3D11Buffer* sources) {
	ID3D11Buffer* const c = step_constants_.Get();
	run(device, { emit_.Get(), { c, sources }, { state.heat.srv.Get() }, heat_[0].uav.Get(), groups_x(heat_[0]), groups_y(heat_[0]), pictures() });
	run(device, { force_.Get(), { c, sources }, { state.velocity.srv.Get(), heat_[0].srv.Get() }, velocity_[0].uav.Get(), groups_x(velocity_[0]), groups_y(velocity_[0]), pictures() });
}

void Solver::solve_pressure(Device& device, ID3D11Buffer* sources) {
	const auto& right = multigrid_.right();
	run(device, { divergence_.Get(), { step_constants_.Get(), sources }, { velocity_[0].srv.Get() }, right.uav.Get(), groups_x(right), groups_y(right), pictures() });
	multigrid_.solve(device);
}

const Device::Texture& Solver::next_pressure(Device& device, const FluidState& state) {
	add_forces(device, state, sources());
	solve_pressure(device, sources());
	return multigrid_.pressure();
}

const Device::Texture& Solver::forced(Device& device, const FluidState& state) {
	add_forces(device, state, sources());
	return velocity_[0];
}

void Solver::step_frame(Device& device, const FluidState& from, const FluidState& to) {
	const auto& [forced, flow] = velocity_;	 // flow：わき出しのない流れ
	const auto& [heat, heat_moved] = heat_;
	const auto& velocity_moved = forced;	 // 力を足した流速は、圧力を引いたら要らない
	const Device::Texture *smoke = &from.smoke, *tint = &from.tint;
	for (int left = stepping_.substeps; left > 0; left--) {	 // 残りの回数
		ID3D11Buffer* const c = left == 1 ? last_constants_.Get() : step_constants_.Get();
		ID3D11Buffer* const s = sources_[static_cast<size_t>(stepping_.substeps - left)].Get();
		const auto pass = [&](const ComPtr<ID3D11ComputeShader>& shader, const Device::Texture& out, const auto&... in) {
			run(device, { shader.Get(), { c, s }, { in.srv.Get()... }, out.uav.Get(), groups_x(out), groups_y(out) });
		};
		add_forces(device, left == stepping_.substeps ? from : to, s);
		solve_pressure(device, s);
		pass(project_, flow, forced, multigrid_.pressure());
		pass(advect_velocity_, velocity_moved, flow);
		pass(correct_velocity_, to.velocity, flow, velocity_moved);
		pass(advect_heat_, heat_moved, flow, heat);
		pass(correct_heat_, to.heat, flow, heat, heat_moved);
		const Device::Texture& smoke_moved = left % 2 == 1 ? to.smoke : smoke_;	 // 交互に書き、最後を to にする
		const Device::Texture& tint_moved = left % 2 == 1 ? to.tint : tint_;
		run(device, { advect_smoke_.Get(), { c, s }, { flow.srv.Get(), smoke->srv.Get(), tint->srv.Get() }, smoke_moved.uav.Get(), groups_x(smoke_moved), groups_y(smoke_moved), pictures(), tint_moved.uav.Get() });
		smoke = &smoke_moved;
		tint = &tint_moved;
	}
}

} // namespace f2d::sim

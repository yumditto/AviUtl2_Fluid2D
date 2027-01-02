#include "sim/solver.h"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <string>
#include <utility>
#include <vector>

#include "core/alias.h"
#include "core/sheet.h"
#include "shaders/advect_heat_cs.h"
#include "shaders/advect_heat_solid_cs.h"
#include "shaders/advect_smoke_cs.h"
#include "shaders/advect_smoke_solid_cs.h"
#include "shaders/advect_tint_cs.h"
#include "shaders/advect_tint_solid_cs.h"
#include "shaders/advect_velocity_cs.h"
#include "shaders/advect_velocity_fine_cs.h"
#include "shaders/advect_velocity_fine_solid_cs.h"
#include "shaders/advect_velocity_solid_cs.h"
#include "shaders/advect_warp_cs.h"
#include "shaders/advect_warp_solid_cs.h"
#include "shaders/blur_cs.h"
#include "shaders/blur_flow_cs.h"
#include "shaders/blur_solid_cs.h"
#include "shaders/correct_heat_cs.h"
#include "shaders/correct_heat_solid_cs.h"
#include "shaders/correct_velocity_cs.h"
#include "shaders/correct_velocity_solid_cs.h"
#include "shaders/cover_cs.h"
#include "shaders/divergence_cs.h"
#include "shaders/divergence_solid_cs.h"
#include "shaders/eddy_cs.h"
#include "shaders/emit_cs.h"
#include "shaders/force_cs.h"
#include "shaders/force_map_cs.h"
#include "shaders/force_map_solid_cs.h"
#include "shaders/force_melt_cs.h"
#include "shaders/force_melt_solid_cs.h"
#include "shaders/force_solid_cs.h"
#include "shaders/gentle_across_cs.h"
#include "shaders/gentle_cs.h"
#include "shaders/project_cs.h"
#include "shaders/project_fine_cs.h"
#include "shaders/project_fine_solid_cs.h"
#include "shaders/project_solid_cs.h"
#include "shaders/solid_flow_cs.h"
#include "shaders/solid_open_cs.h"

namespace f2d::sim {

namespace {

// fluid.hlsli の Step と同じ並び
struct StepConstants {
	int32_t cells[2];
	float cell[2];
	float origin[2];
	float texel[2];
	Border low[2], high[2];
	float slope[2];
	float size, dt;
	float wind[2];
	float heat_keep, smoke_keep, flow_keep;
	float unused[3];
};
static_assert(sizeof(StepConstants) == 96);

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
bool create_warp(Device& device, const Grid& g, Device::Texture& out, std::wstring& error, Place place = Place::Vram) {
	return device.create_texture(static_cast<UINT>(g.smoke_x), static_cast<UINT>(g.smoke_y), DXGI_FORMAT_R32G32B32A32_FLOAT, out, error, place);
}

} // namespace

bool FluidState::create(Device& device, const Grid& grid, std::wstring& error, Place place) {
	if (grid.map)
		return create_velocity(device, grid, velocity, error, place) && create_warp(device, grid, warp, error, place);
	return create_velocity(device, grid, velocity, error, place) && (grid.dye || create_heat(device, grid, heat, error, place)) && create_smoke(device, grid, smoke, error, place) &&
		   (!grid.tint || create_smoke(device, grid, tint, error, place));
}

void FluidState::copy_from(Device& device, const FluidState& other) const {
	for (const auto part : { &FluidState::velocity, &FluidState::heat, &FluidState::smoke, &FluidState::tint, &FluidState::warp })
		if ((this->*part).texture) device.context()->CopyResource((this->*part).texture.Get(), (other.*part).texture.Get());
}

size_t FluidState::bytes(const Grid& g) {
	const auto area = [](int w, int h) { return static_cast<size_t>(w) * static_cast<size_t>(h); };
	if (g.map) return area(g.nx + 1, g.ny + 1) * 8 + area(g.smoke_x, g.smoke_y) * 16;
	return area(g.nx + 1, g.ny + 1) * 8 + (g.dye ? 0 : area(g.nx, g.ny) * 4) + area(g.smoke_x, g.smoke_y) * (g.tint ? 16 : 8);
}

void FluidState::clear(Device& device, const std::array<float, 2>& wind) const {
	const float zero[4] = {}, flow[4] = { wind[0], wind[1] };
	device.context()->ClearUnorderedAccessViewFloat(velocity.uav.Get(), flow);
	for (const Device::Texture* const t : { &heat, &smoke, &tint, &warp })
		if (t->uav) device.context()->ClearUnorderedAccessViewFloat(t->uav.Get(), zero);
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
	if (!create_velocity(device, grid, eddies_, error) || (grid.solid && !create_velocity(device, grid, spread_, error))) return false;
	if (grid.map) {
		if (!create_warp(device, grid, warp_, error) || !device.create_texture(static_cast<UINT>(grid.nx), static_cast<UINT>(grid.ny), DXGI_FORMAT_R16_FLOAT, cover_, error)) return false;
	} else {
		for (size_t i = 0; !grid.dye && i < std::size(heat_); i++)
			if (!create_heat(device, grid, heat_[i], error)) return false;
		if (!create_smoke(device, grid, smoke_, error) || (grid.tint && !create_smoke(device, grid, tint_, error))) return false;
	}
	for (size_t i = 0; grid.fine && i < (grid.solid ? 2 : 1); i++)
		if (!create_velocity(device, grid, turned_[i], error)) return false;
	if (!multigrid_.prepare(device, grid, error)) return false;
	grid_ = grid;
#define F2D_MAKE(name, out) device.create_compute(name, sizeof(name), out, error)
	// 障害物があるときは、障害物を見る方を使う
#define F2D_MAKE_EITHER(name, out) (grid.solid ? F2D_MAKE(g_##name##_solid_cs, out) : F2D_MAKE(g_##name##_cs, out))
	const bool common = F2D_MAKE(g_eddy_cs, eddy_) && F2D_MAKE(g_gentle_cs, gentle_) && F2D_MAKE(g_gentle_across_cs, gentle_across_) && F2D_MAKE(g_blur_flow_cs, blur_flow_) && (!grid.solid || (F2D_MAKE(g_solid_open_cs, open_) && F2D_MAKE(g_solid_flow_cs, flow_))) && F2D_MAKE_EITHER(divergence, divergence_) &&
						F2D_MAKE_EITHER(project, project_) && (grid.fine ? F2D_MAKE_EITHER(advect_velocity_fine, advect_velocity_) && F2D_MAKE_EITHER(project_fine, project_turned_) : F2D_MAKE_EITHER(advect_velocity, advect_velocity_) && F2D_MAKE_EITHER(correct_velocity, correct_velocity_));
	if (!common) return false;
	if (grid.map) return F2D_MAKE_EITHER(force_map, force_) && F2D_MAKE_EITHER(advect_warp, advect_warp_) && F2D_MAKE(g_cover_cs, cover_shader_);
	if (grid.dye) return F2D_MAKE_EITHER(force_melt, force_) && F2D_MAKE_EITHER(blur, blur_) && F2D_MAKE_EITHER(advect_tint, advect_smoke_);
	return F2D_MAKE(g_emit_cs, emit_) && F2D_MAKE_EITHER(force, force_) && F2D_MAKE_EITHER(blur, blur_) && F2D_MAKE_EITHER(advect_heat, advect_heat_) && F2D_MAKE_EITHER(correct_heat, correct_heat_) &&
		   (grid.tint ? F2D_MAKE_EITHER(advect_tint, advect_smoke_) : F2D_MAKE_EITHER(advect_smoke, advect_smoke_));
#undef F2D_MAKE_EITHER
#undef F2D_MAKE
}

const Device::Texture* Solver::corners(Device& device, UINT width, UINT height, std::wstring& error) {
	if ((corners_.width != width || corners_.height != height) && !device.create_texture(width, height, DXGI_FORMAT_R32G32B32A32_FLOAT, corners_, error)) return nullptr;
	return &corners_;
}

bool Solver::use(Device& device, const SimSetup& setup, const FrameParams& p, int frame, Pictures* pictures, std::wstring& error) {
	Used asked{ setup, p, frame, {}, {}, 0 };
	std::array<const Pictures::Picture*, kMaxSources> found{};
	for (size_t k = 0; k < kMaxSources; k++) {
		const SourceParams& s = p.sources[k];
		if (s.kind != SourceKind::Layer || !s.picture || !pictures) continue;
		found[k] = pictures->find(device, s.picture);
		if (found[k]) asked.pictures[k] = s.picture;
	}
	std::array<const Pictures::Picture*, kMaxObstacles> outlines{};
	for (size_t k = 0; k < kMaxObstacles; k++) {
		const ObstacleParams& o = p.obstacles[k];
		if (o.kind != ObstacleKind::Layer || !o.picture || !pictures) continue;
		outlines[k] = pictures->find(device, o.picture);
		if (outlines[k]) asked.shapes[k] = o.picture;
	}
	const Pictures::Picture* const cloth = grid_.map && p.sheet.picture && pictures ? pictures->find(device, p.sheet.picture) : nullptr;
	if (cloth) asked.sheet = p.sheet.picture;
	if (used_ == asked) return true;
	used_.reset();
	FrameParams moving = p;	 // 止まっていても、確認表示の圧力は、いつもの速さで求める
	still_ = p.speed <= 0.0;
	if (still_) moving.speed = 1.0;
	stepping_ = make_stepping(setup, moving);
	const auto f = [](double v) { return static_cast<float>(v); };
	std::string bytes;	// 作った定数の全部
	const auto constants = [&](const auto& data, ComPtr<ID3D11Buffer>& out) {
		bytes.append(reinterpret_cast<const char*>(&data), sizeof(data));
		return device.create_constants(&data, sizeof(data), out, error);
	};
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
	std::copy_n(wind_of(p).begin(), 2, c.wind);
	// 1回ごとに少しずつ冷まして消す。フレームの終わりにまとめると、速い流れの中で、フレームごとの縞になる
	c.heat_keep = f(keep_ratio(p.cooling, stepping_.dt));
	c.smoke_keep = f(keep_ratio(p.fade, stepping_.dt));
	c.flow_keep = f(keep_ratio(p.damping, stepping_.dt));
	if (!constants(c, step_constants_)) return false;
	stirred_ = p.swirl > 0.0 || p.turbulence > 0.0 || p.sheet.flow > 0.0f;
	// 粘りは1回ごとに、煙と熱の広がりは1フレームに1度だけ効かせる
	const auto widen = [&](double strength, double time, double x, double y, std::array<ComPtr<ID3D11Buffer>, 2>& out) {
		out = {};
		return strength <= 0.0 || (constants(make_blur(strength, time, x, false), out[0]) && constants(make_blur(strength, time, y, true), out[1]));
	};
	if (!widen(viscosity_of(p), stepping_.dt, grid_.cell_x, grid_.cell_y, thicken_) || !widen(diffusion_of(p), stepping_.flow_time, grid_.texel_x, grid_.texel_y, spread_smoke_) ||
		!widen(diffusion_of(p), stepping_.flow_time, grid_.cell_x, grid_.cell_y, spread_heat_)) return false;
	LayerSizes layers;
	for (size_t k = 0; k < kMaxSources; k++) {
		if (!found[k]) continue;
		const SourceParams& s = p.sources[k];
		if (!stamps_[k].make(device, s.picture, *found[k], s.width, s.height, s.blur, std::max(setup.texel, 0.5), error)) return false;
		const Stamp::Size& size = stamps_[k].size();
		layers[k] = { size.width, size.height, size.half_x, size.half_y, found[k]->channel == Channel::Color };
	}
	std::array<float, 2> cloth_half{};
	if (cloth) {
		// 力を掛ける所を決めるだけなので、升目の大きさでよい
		const Pose& pose = p.sheet.pose;
		if (!stamps_[0].make(device, p.sheet.picture, *cloth, pose.scale_x, pose.scale_y, grid_.cell * 2.0, grid_.cell, error)) return false;
		cloth_half = { stamps_[0].size().half_x, stamps_[0].size().half_y };
	}
	sheet_moves_ = p.sheet.pose != p.sheet.from;
	ShapeSizes shapes;
	for (size_t k = 0; k < kMaxObstacles; k++) {
		if (!outlines[k]) continue;
		const ObstacleParams& o = p.obstacles[k];
		if (!shapes_[k].make(device, o.picture, *outlines[k], o.width, o.height, std::max(setup.texel, 0.5), error)) return false;
		shapes[k] = shapes_[k].size();
	}
	steps_.resize(static_cast<size_t>(stepping_.substeps));
	for (int i = 0; i < stepping_.substeps; i++) {
		Step& step = steps_[static_cast<size_t>(i)];
		const Emitters emitters = make_emitters(setup, grid_, moving, frame, i, layers);
		if (!constants(emitters, step.source_constants) || !constants(make_motion(setup, grid_, moving, frame, i), step.motion_constants)) return false;
		if ((grid_.map || grid_.dye) && !constants(make_sheet(setup, p, frame, i, cloth_half), step.sheet_constants)) return false;
		step.solids = make_solids(setup, grid_, moving, i, shapes);
		const struct {	// solids.hlsli の Solids と同じ並び
			Solids solids;
			int32_t count, unused[3];
		} solid_constants{ step.solids, count_of(step.solids), {} };
		if (grid_.solid && !constants(solid_constants, step.solid_constants)) return false;
	}
	values_ = hash_text(bytes);
	used_ = std::move(asked);
	return true;
}

void Solver::add_things(Dispatch& pass, const Step& step) const {
	pass.constants[0] = step_constants_.Get();
	pass.constants[1] = step.source_constants.Get();
	pass.constants[2] = pass.constants[2] ? pass.constants[2] : step.motion_constants.Get();
	for (size_t k = 0; used_ && k < kMaxSources; k++)
		if (used_->pictures[k]) pass.pictures[k] = stamps_[k].view();
	pass.constants[4] = step.sheet_constants.Get();
	if (used_ && used_->sheet) pass.pictures[0] = stamps_[0].view();
	if (!grid_.solid) return;
	pass.constants[3] = step.solid_constants.Get();
	pass.inputs[3] = multigrid_.open().srv.Get();
	for (size_t k = 0; used_ && k < kMaxObstacles; k++)
		if (used_->shapes[k]) pass.shapes[k] = shapes_[k].view();
}

void Solver::dispatch(Device& device, const ComPtr<ID3D11ComputeShader>& shader, const Step& step, std::array<ID3D11ShaderResourceView*, 3> inputs, const Device::Texture& out,
					  const Device::Texture* out2, const Device::Texture* eddies) const {
	Dispatch pass;
	pass.shader = shader.Get();
	std::copy(inputs.begin(), inputs.end(), pass.inputs.begin());
	pass.output = out.uav.Get();
	pass.output2 = out2 ? out2->uav.Get() : nullptr;
	pass.eddies = eddies ? eddies->srv.Get() : nullptr;
	pass.groups_x = groups_x(out);
	pass.groups_y = groups_y(out);
	add_things(pass, step);
	run(device, pass);
}

// 升目の辺の、障害物でふさがれずに開いている割合を求める。障害物が動いていなければ、前の物を使う
void Solver::open_faces(Device& device, const Step& step) {
	const Opened asked{ step.solids, used_->shapes };
	if (!grid_.solid || opened_ == asked) return;
	Dispatch pass;
	pass.shader = open_.Get();
	add_things(pass, step);
	pass.inputs[3] = nullptr;  // これから書く所
	pass.output = multigrid_.open().uav.Get();
	pass.groups_x = groups_x(multigrid_.open());
	pass.groups_y = groups_y(multigrid_.open());
	run(device, pass);
	multigrid_.spread_open(device);
	opened_ = asked;
}

void Solver::blur(Device& device, const ComPtr<ID3D11ComputeShader>& shader, const std::array<ComPtr<ID3D11Buffer>, 2>& constants, const Step& step, const Device::Texture& from, const Device::Texture& middle,
				  const Device::Texture& to) const {
	for (size_t i = 0; i < 2; i++) {
		const Device::Texture& out = i == 0 ? middle : to;
		Dispatch pass;
		pass.shader = shader.Get();
		pass.constants[2] = constants[i].Get();
		pass.inputs[0] = (i == 0 ? from : middle).srv.Get();
		pass.output = out.uav.Get();
		pass.groups_x = groups_x(out);
		pass.groups_y = groups_y(out);
		add_things(pass, step);
		run(device, pass);
	}
}

void Solver::add_forces(Device& device, const Device::Texture& velocity, const Device::Texture& heat, const Device::Texture& smoke, const Step& step) {
	open_faces(device, step);
	if (stirred_) dispatch(device, eddy_, step, { velocity.srv.Get() }, eddies_);
	if (!grid_.map && !grid_.dye) dispatch(device, emit_, step, { heat.srv.Get(), velocity.srv.Get() }, heat_[0]);
	dispatch(device, force_, step, { velocity.srv.Get(), heat_[0].srv.Get(), smoke.srv.Get() }, velocity_[0], nullptr, &eddies_);
	if (thicken_[0]) blur(device, blur_flow_, thicken_, step, velocity_[0], velocity_[1], velocity_[0]);
}

void Solver::solve_pressure(Device& device, const Step& step) {
	dispatch(device, divergence_, step, { velocity_[0].srv.Get() }, multigrid_.right());
	multigrid_.solve(device);
}

// 升目ごとの、絵の濃さを求める
void Solver::make_cover(Device& device, const Step& step, const Device::Texture& warp) {
	dispatch(device, cover_shader_, step, { nullptr, warp.srv.Get() }, cover_);
}

void Solver::add_forces(Device& device, const FluidState& state) {
	if (grid_.map) make_cover(device, steps_.back(), state.warp);
	add_forces(device, state.velocity, state.heat, grid_.map ? cover_ : state.smoke, steps_.back());
}

const Device::Texture& Solver::next_pressure(Device& device, const FluidState& state) {
	add_forces(device, state);
	solve_pressure(device, steps_.back());
	return multigrid_.pressure();
}

const Device::Texture& Solver::forced(Device& device, const FluidState& state) {
	add_forces(device, state);
	return velocity_[0];
}

// eddies_ は、なめらかにした流速
void Solver::carry(Device& device, const ComPtr<ID3D11ComputeShader>& shader, const Step& step, std::array<ID3D11ShaderResourceView*, 2> inputs, const Device::Texture& out, const Device::Texture* out2) const {
	dispatch(device, shader, step, { flow().srv.Get(), inputs[0], inputs[1] }, out, out2, &eddies_);
}

// velocity と out は同じ物でもよい。終わると、flow() がわき出しのない流れ、eddies_ がそれをなめらかにした物になる
void Solver::move_flow(Device& device, const Step& step, int left, const Device::Texture& velocity, const Device::Texture& heat, const Device::Texture& smoke, const Device::Texture& out) {
	const auto& [forced, projected] = velocity_;
	const auto& velocity_moved = forced;  // 力を足した流速は、圧力を引いたら要らない
	const auto pass = [&](const ComPtr<ID3D11ComputeShader>& shader, const Device::Texture& to, const auto&... in) { dispatch(device, shader, step, { in.srv.Get()... }, to); };
	add_forces(device, velocity, heat, smoke, step);
	solve_pressure(device, step);
	// 「高品質」（advection-reflection）：2回で1組。圧力は、流れを消すわき出しと一緒に、渦の勢いも少し削る。1組の2回目では、
	// 圧力が変えた分を2倍にして引いた流速を流し、1回目で削れた分を戻す
	const bool turn = grid_.fine && left % 2 == 1;
	if (turn) dispatch(device, project_turned_, step, { forced.srv.Get(), multigrid_.pressure().srv.Get() }, projected, &turned_[0]);
	else pass(project_, projected, forced, multigrid_.pressure());
	if (grid_.solid) pass(flow_, spread_, projected);
	pass(gentle_across_, velocity_[0], flow());	 // 力を足した流速は、もう要らない
	pass(gentle_, eddies_, velocity_[0]);
	if (grid_.fine) {
		if (turn && grid_.solid) pass(flow_, turned_[1], turned_[0]);
		carry(device, advect_velocity_, step, { (turn ? turned_[grid_.solid ? 1 : 0] : flow()).srv.Get() }, out);
	} else {
		carry(device, advect_velocity_, step, {}, velocity_moved);
		carry(device, correct_velocity_, step, { velocity_moved.srv.Get() }, out);
	}
}

// 「流体化」：流れを進めて、絵の曲がり方を、流れに乗せる
void Solver::step_map(Device& device, const FluidState& from, const FluidState& to) {
	if (still_ && !sheet_moves_) {
		to.copy_from(device, from);
		return;
	}
	if (still_) device.context()->CopyResource(to.velocity.texture.Get(), from.velocity.texture.Get());
	const Device::Texture *velocity = &from.velocity, *warp = &from.warp;
	for (int left = stepping_.substeps; left > 0; left--) {
		const Step& step = steps_[static_cast<size_t>(stepping_.substeps - left)];
		if (!still_) {
			make_cover(device, step, *warp);
			move_flow(device, step, left, *velocity, {}, cover_, to.velocity);
			velocity = &to.velocity;
		}
		const Device::Texture& moved = left % 2 == 1 ? to.warp : warp_;	 // 交互に書き、最後を to にする
		carry(device, advect_warp_, step, { warp->srv.Get() }, moved);
		warp = &moved;
	}
}

void Solver::step_frame(Device& device, const FluidState& from, const FluidState& to) {
	if (grid_.map) return step_map(device, from, to);
	const auto& [heat, heat_moved] = heat_;
	const Device::Texture *velocity = &from.velocity, *heat_before = &from.heat, *smoke = &from.smoke, *tint = &from.tint;
	if (still_) {
		to.copy_from(device, from);
		return;
	}
	if (spread_smoke_[0]) {
		// 下のくり返しの1回目が書かない方の画像に入れる
		const bool odd = stepping_.substeps % 2 == 1;
		const Step& step = steps_.front();
		open_faces(device, step);
		if (!grid_.dye) blur(device, blur_, spread_heat_, step, from.heat, heat, heat_moved);
		blur(device, blur_, spread_smoke_, step, from.smoke, odd ? to.smoke : smoke_, odd ? smoke_ : to.smoke);
		if (grid_.tint) blur(device, blur_, spread_smoke_, step, from.tint, odd ? to.tint : tint_, odd ? tint_ : to.tint);
		heat_before = &heat_moved;
		smoke = odd ? &smoke_ : &to.smoke;
		tint = odd ? &tint_ : &to.tint;
	}
	for (int left = stepping_.substeps; left > 0; left--) {	 // 残りの回数
		const Step& step = steps_[static_cast<size_t>(stepping_.substeps - left)];
		move_flow(device, step, left, *velocity, *heat_before, *smoke, to.velocity);
		velocity = &to.velocity;
		heat_before = &to.heat;
		if (!grid_.dye) {
			carry(device, advect_heat_, step, { heat.srv.Get() }, heat_moved);
			carry(device, correct_heat_, step, { heat.srv.Get(), heat_moved.srv.Get() }, to.heat);
		}
		const Device::Texture& smoke_moved = left % 2 == 1 ? to.smoke : smoke_;	 // 交互に書き、最後を to にする
		const Device::Texture& tint_moved = left % 2 == 1 ? to.tint : tint_;
		carry(device, advect_smoke_, step, { smoke->srv.Get(), tint->srv.Get() }, smoke_moved, &tint_moved);
		smoke = &smoke_moved;
		tint = &tint_moved;
	}
}

} // namespace f2d::sim

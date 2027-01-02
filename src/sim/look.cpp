#include "sim/look.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

#include "core/sheet.h"
#include "shaders/glow_bright_cs.h"
#include "shaders/glow_cs.h"
#include "shaders/glow_last_cs.h"
#include "shaders/home_cs.h"
#include "shaders/light_cs.h"
#include "shaders/sheet_cs.h"
#include "shaders/sheet_dye_cs.h"
#include "shaders/sheet_dye_solid_cs.h"
#include "shaders/smoke_cs.h"
#include "shaders/smoke_solid_cs.h"
#include "shaders/view_cs.h"
#include "shaders/view_solid_cs.h"

namespace f2d::sim {

namespace {

float f(double v) { return static_cast<float>(v); }
constexpr double kRadian = std::numbers::pi / 180.0;
constexpr DXGI_FORMAT kColor = DXGI_FORMAT_R16G16B16A16_FLOAT;

} // namespace

bool Look::open_target(Device& device, ID3D11Texture2D* target, Dispatch& pass, std::wstring& error) {
	D3D11_TEXTURE2D_DESC d{};
	target->GetDesc(&d);
	output_.Reset();
	if (d.BindFlags & D3D11_BIND_UNORDERED_ACCESS) {
		const HRESULT hr = device.device()->CreateUnorderedAccessView(target, nullptr, &output_);
		if (FAILED(hr)) {
			error = hr_text(L"本体の画像に書けない", hr);
			return false;
		}
		pass.output = output_.Get();
	} else {
		if ((own_.width != d.Width || own_.height != d.Height || own_.format != d.Format) && !device.create_texture(d.Width, d.Height, d.Format, own_, error)) return false;
		pass.output = own_.uav.Get();
	}
	pass.groups_x = groups_of(d.Width);
	pass.groups_y = groups_of(d.Height);
	return true;
}

void Look::finish(Device& device, ID3D11Texture2D* target) {
	if (!output_) device.context()->CopyResource(target, own_.texture.Get());
	output_.Reset();
}

bool Look::draw(Device& device, Solver& solver, const FluidState& state, View view, const LookParams& params, ID3D11Texture2D* target, std::wstring& error) {
	if (generation_ != device.generation()) {
		*this = Look{};
		generation_ = device.generation();
	}
	Shaders& shaders = shaders_[solver.grid().solid ? 1 : 0];
	if (!shaders.view || !shaders.smoke) {
		const bool made = solver.grid().solid
							  ? device.create_compute(g_view_solid_cs, sizeof(g_view_solid_cs), shaders.view, error) && device.create_compute(g_smoke_solid_cs, sizeof(g_smoke_solid_cs), shaders.smoke, error)
							  : device.create_compute(g_view_cs, sizeof(g_view_cs), shaders.view, error) && device.create_compute(g_smoke_cs, sizeof(g_smoke_cs), shaders.smoke, error);
		if (!made) return false;
	}
	D3D11_TEXTURE2D_DESC d{};
	target->GetDesc(&d);
	Dispatch pass;
	if (!open_target(device, target, pass, error)) return false;
	if (view == View::Result) {
		if (!draw_smoke(device, solver, state, params, d.Width, d.Height, pass, error)) return false;
		finish(device, target);
		return true;
	}
	struct {  // view_cs.hlsl の View と同じ並び
		float colors[kMaxSources][4];
		uint32_t screen[2];
		uint32_t view;
		uint32_t unused;
	} c{};
	static_assert(sizeof(c) == 80);
	for (size_t k = 0; k < kMaxSources; k++) {
		c.colors[k][0] = params.colors[k].r;
		c.colors[k][1] = params.colors[k].g;
		c.colors[k][2] = params.colors[k].b;
	}
	c.screen[0] = d.Width;
	c.screen[1] = d.Height;
	c.view = static_cast<uint32_t>(view);
	ComPtr<ID3D11Buffer> constants;
	if (!device.create_constants(&c, sizeof(c), constants, error)) return false;
	pass.shader = shaders.view.Get();
	pass.inputs = { state.velocity.srv.Get(), state.heat.srv.Get(), view == View::Pressure ? solver.next_pressure(device, state).srv.Get() : nullptr };
	pass.constants[2] = constants.Get();
	solver.add_things(pass);
	run(device, pass);
	finish(device, target);
	return true;
}

bool Look::draw_smoke(Device& device, Solver& solver, const FluidState& state, const LookParams& params, UINT width, UINT height, Dispatch& pass, std::wstring& error) {
	canvas_ = Canvas::share(device, width, height);
	const Grid& grid = solver.grid();
	const Device::Texture& smoke = state.smoke;
	const UINT half_x = std::max(smoke.width / 2, 1u), half_y = std::max(smoke.height / 2, 1u);
	const double span = 2.0 * std::max(grid.texel_x, grid.texel_y);	 // 縮めた絵の、いちばん細かい段の1画素の大きさ（px）
	const bool lit = params.shadow > 0.0 || params.relief > 0.0, soft = params.softness > 0.5;
	constexpr size_t kLevels = 6;
	if (lit || soft) {
		if (!canvas_->smoke.prepare(device, half_x, half_y, smoke.format, kLevels, error) || !shrinker_.fill(device, canvas_->smoke, 0, error, smoke.srv.Get(), smoke.width, smoke.height)) return false;
	}
	if (soft && state.tint.texture) {
		if (!canvas_->tint.prepare(device, half_x, half_y, smoke.format, kLevels, error) || !shrinker_.fill(device, canvas_->tint, 0, error, state.tint.srv.Get(), smoke.width, smoke.height)) return false;
	}
	const float way[2] = { f(std::cos(params.light_direction * kRadian)), f(std::sin(params.light_direction * kRadian)) };
	if (lit) {
		constexpr double kCoarse = 4.0;	 // 光を求める細かさ（px）
		const UINT w = static_cast<UINT>(std::max(std::lround(smoke.width * grid.texel_x / kCoarse), 1L)), h = static_cast<UINT>(std::max(std::lround(smoke.height * grid.texel_y / kCoarse), 1L));
		Device::Texture& light = canvas_->light;
		if ((light.width != w || light.height != h) && !device.create_texture(w, h, kColor, light, error)) return false;
		const float c[8] = { way[0], way[1], f(params.density), f(params.contrast), f(2.0 * grid.texel_x), f(2.0 * grid.texel_y) };	 // light_cs.hlsl の Light と同じ並び
		ComPtr<ID3D11Buffer> constants;
		if (!device.create_constants(c, sizeof(c), constants, error)) return false;
		if (!light_ && !device.create_compute(g_light_cs, sizeof(g_light_cs), light_, error)) return false;
		Dispatch find;
		find.shader = light_.Get();
		find.constants[2] = constants.Get();
		find.inputs[0] = canvas_->smoke.srv.Get();
		find.output = light.uav.Get();
		find.groups_x = groups_of(w);
		find.groups_y = groups_of(h);
		solver.add_things(find);
		run(device, find);
	}

	struct {  // smoke_cs.hlsl の Smoke と同じ並び
		float colors[kMaxSources][4];
		float gradient[kMaxStops][4];
		float shadow_color[3], gradient_width;
		float light_color[3], density;
		uint32_t screen[2];
		float light_way[2];
		int32_t coloring, stops;
		float contrast, softness, shadow, relief, exposure, soft_level;
	} c{};
	static_assert(sizeof(c) == 272);
	const auto put = [](float (&to)[4], const LookParams::Color& color, float w) { to[0] = color.r, to[1] = color.g, to[2] = color.b, to[3] = w; };
	for (size_t k = 0; k < kMaxSources; k++)
		if (!solver.has_color(k)) put(c.colors[k], params.colors[k], 0.0f);	 // 絵の色を使う発生源の色は、state.tint にある
	c.stops = std::clamp(params.stops, 1, kMaxStops);
	for (size_t i = 0; i < static_cast<size_t>(c.stops); i++) put(c.gradient[i], params.gradient[i].color, params.gradient[i].at);
	const LookParams::Color &dark = params.shadow_color, &bright = params.light_color;
	const float strength = f(params.light_strength);
	c.shadow_color[0] = lit ? dark.r : bright.r * strength, c.shadow_color[1] = lit ? dark.g : bright.g * strength, c.shadow_color[2] = lit ? dark.b : bright.b * strength;
	c.light_color[0] = bright.r * strength, c.light_color[1] = bright.g * strength, c.light_color[2] = bright.b * strength;
	c.gradient_width = f(std::max(params.gradient_width, 1e-3));
	c.density = f(params.density);
	c.screen[0] = width;
	c.screen[1] = height;
	c.light_way[0] = way[0], c.light_way[1] = way[1];
	c.coloring = static_cast<int32_t>(params.coloring);
	c.contrast = f(params.contrast);
	c.softness = f(params.softness);
	c.shadow = f(params.shadow);
	c.relief = f(params.relief);
	c.exposure = f(params.exposure);
	// 縮めた絵の段 n は、標準偏差が画素の大きさの0.65倍のぼかしになる
	constexpr double kSoftest = 10.0;  // 縁の柔らかさ100の、標準偏差（px）
	const double wide = (params.softness - 0.5) * 2.0 * kSoftest / (0.65 * span);
	c.soft_level = f(wide < 1.0 ? std::max(wide, 0.0) - 1.0 : std::min(std::log2(wide), static_cast<double>(kLevels) - 2.0));
	ComPtr<ID3D11Buffer> constants;
	if (!device.create_constants(&c, sizeof(c), constants, error)) return false;

	const bool glows = params.glow > 0.0;
	ID3D11UnorderedAccessView* const last = pass.output;
	if (glows) {
		Device::Texture& drawn = canvas_->drawn;
		if (!drawn.texture && !device.create_texture(width, height, kColor, drawn, error)) return false;
		pass.output = drawn.uav.Get();
	}
	pass.shader = shaders_[grid.solid ? 1 : 0].smoke.Get();
	pass.constants[2] = constants.Get();
	pass.inputs = { smoke.srv.Get(), state.tint.srv.Get() };
	solver.add_things(pass);
	pass.pictures = { soft ? canvas_->smoke.srv.Get() : nullptr, soft && state.tint.texture ? canvas_->tint.srv.Get() : nullptr, lit ? canvas_->light.srv.Get() : nullptr,
					  params.coloring == Coloring::Heat ? state.heat.srv.Get() : params.coloring == Coloring::Speed ? state.velocity.srv.Get() : nullptr };
	run(device, pass);
	if (!glows) return true;
	pass = {};
	pass.output = last;
	pass.groups_x = groups_of(width);
	pass.groups_y = groups_of(height);
	return add_glow(device, solver, params, pass, error);
}

bool Look::add_glow(Device& device, Solver& solver, const LookParams& params, Dispatch& pass, std::wstring& error) {
	const Device::Texture& drawn = canvas_->drawn;
	Chain &bright = canvas_->bright, &glow = canvas_->glow;
	// 「にじみの広さ」の半分ほどの大きさの画素の段を中心に、まわりの段も混ぜる（光源の近くほど明るく、遠くまでなだらかに）
	const double middle = std::max(std::log2(params.glow_size / 2.0), 1.0);	 // 元の絵を0段目とした段
	const size_t most = static_cast<size_t>(std::ceil(middle)) + 1;
	const UINT half_x = std::max(drawn.width / 2, 1u), half_y = std::max(drawn.height / 2, 1u);
	if (!bright.prepare(device, half_x, half_y, kColor, 10, error) || !glow.prepare(device, half_x, half_y, kColor, 10, error)) return false;
	const size_t count = std::min(most, bright.levels.size());
	std::vector<double> parts;
	double sum = 0.0;
	for (size_t i = 0; i < count; i++) {
		const double away = static_cast<double>(i + 1) - middle;
		sum += parts.emplace_back(std::exp(-away * away / 2.0));
	}
	const auto draw = [&](ComPtr<ID3D11ComputeShader>& shader, const void* code, size_t size, Dispatch& to, UINT to_x, UINT to_y, UINT from_x, UINT from_y, double own) {
		const struct {	// glow_cs.hlsl の Glow と同じ並び
			uint32_t to[2], from[2];
			float own, unused[3];
		} c{ { to_x, to_y }, { from_x, from_y }, f(own), {} };
		ComPtr<ID3D11Buffer> constants;
		if (!shader && !device.create_compute(code, size, shader, error)) return false;
		if (!device.create_constants(&c, sizeof(c), constants, error)) return false;
		to.shader = shader.Get();
		to.constants[2] = constants.Get();
		to.groups_x = groups_of(to_x);
		to.groups_y = groups_of(to_y);
		solver.add_things(to);
		run(device, to);
		return true;
	};
	Dispatch first;
	first.inputs[0] = drawn.srv.Get();
	first.output = bright.levels[0].uav.Get();
	if (!draw(glow_bright_, g_glow_bright_cs, sizeof(g_glow_bright_cs), first, half_x, half_y, drawn.width, drawn.height, 1.0) || !shrinker_.fill(device, bright, 1, error)) return false;
	for (size_t i = count; i-- > 0;) {
		const auto &to = glow.levels[i], &wide = glow.levels[std::min(i + 1, glow.levels.size() - 1)];
		Dispatch add;
		add.inputs = { bright.levels[i].srv.Get(), i + 1 < count ? wide.srv.Get() : nullptr };
		add.output = to.uav.Get();
		if (!draw(glow_, g_glow_cs, sizeof(g_glow_cs), add, to.width, to.height, wide.width, wide.height, parts[i] / sum)) return false;
	}
	pass.inputs = { drawn.srv.Get(), glow.levels[0].srv.Get() };
	return draw(glow_last_, g_glow_last_cs, sizeof(g_glow_last_cs), pass, drawn.width, drawn.height, half_x, half_y, params.glow);
}

bool Look::draw_sheet(Device& device, Solver& solver, const FluidState& state, const SheetLook& look, bool flow_map, ID3D11Texture2D* target, std::wstring& error) {
	if (generation_ != device.generation()) {
		*this = Look{};
		generation_ = device.generation();
	}
	const bool dye = solver.grid().dye;	 // 「絵を出し続ける」：絵は曲げないので、元の位置は要らない
	ComPtr<ID3D11ComputeShader>& shader = !dye ? sheet_ : solver.grid().solid ? dye_solid_ : dye_;
	if (!shader) {
		const bool made = !dye					   ? device.create_compute(g_home_cs, sizeof(g_home_cs), home_shader_, error) && device.create_compute(g_sheet_cs, sizeof(g_sheet_cs), shader, error)
						  : solver.grid().solid ? device.create_compute(g_sheet_dye_solid_cs, sizeof(g_sheet_dye_solid_cs), shader, error)
												   : device.create_compute(g_sheet_dye_cs, sizeof(g_sheet_dye_cs), shader, error);
		if (!made) return false;
	}
	D3D11_TEXTURE2D_DESC d{};
	target->GetDesc(&d);
	const Device::Texture* home = nullptr;
	if (!dye) {
		home = solver.corners(device, d.Width + 1, d.Height + 1, error);
		if (!home) return false;
		D3D11_SHADER_RESOURCE_VIEW_DESC v{};
		look.picture->GetDesc(&v);
		ComPtr<ID3D11Resource> from;
		look.picture->GetResource(&from);
		if (!small_.prepare(device, look.width, look.height, v.Format, SIZE_MAX, error)) return false;
		device.context()->CopySubresourceRegion(small_.texture.Get(), 0, 0, 0, 0, from.Get(), 0, nullptr);
		if (!shrinker_.fill(device, small_, 1, error)) return false;
		Dispatch find;
		solver.add_things(find);
		find.shader = home_shader_.Get();
		find.inputs = { nullptr, state.warp.srv.Get() };
		find.output = home->uav.Get();
		find.groups_x = groups_of(home->width);
		find.groups_y = groups_of(home->height);
		run(device, find);
	}

	Dispatch pass;
	if (!open_target(device, target, pass, error)) return false;
	const Affine back = placed(look.pose, d.Width, d.Height).inverse();
	const struct {	// sheet_cs.hlsl の Cloth と同じ並び
		float to_picture[2][4];
		float middle[2];
		uint32_t screen[2], pixels[2];
		float restore, left;
		uint32_t kind, goes_on, levels;
		float edge;
	} c{ { { f(back.xx), f(back.xy), f(back.dx + look.width * 0.5), 0.0f }, { f(back.yx), f(back.yy), f(back.dy + look.height * 0.5), 0.0f } },
		 { f(d.Width * 0.5 + look.pose.x), f(d.Height * 0.5 + look.pose.y) },
		 { d.Width, d.Height },
		 { look.width, look.height },
		 f(look.restore),
		 f(look.left),
		 flow_map && !dye ? 1u : 0u,
		 look.goes_on ? 1u : 0u,
		 static_cast<uint32_t>(dye ? 1 : small_.levels.size()),
		 f(look.edge) };
	static_assert(sizeof(c) == 80);
	ComPtr<ID3D11Buffer> constants;
	if (!device.create_constants(&c, sizeof(c), constants, error)) return false;
	pass.constants[2] = constants.Get();
	pass.shader = shader.Get();
	if (dye) pass.inputs = { state.smoke.srv.Get(), state.tint.srv.Get(), look.picture };
	else pass.inputs = { home->srv.Get(), nullptr, small_.srv.Get() };
	solver.add_things(pass);
	run(device, pass);
	finish(device, target);
	return true;
}

} // namespace f2d::sim

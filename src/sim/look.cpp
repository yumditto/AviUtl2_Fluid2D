#include "sim/look.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

#include "core/sheet.h"
#include "shaders/bleed_cs.h"
#include "shaders/glow_bright_cs.h"
#include "shaders/glow_cs.h"
#include "shaders/glow_last_cs.h"
#include "shaders/home_cs.h"
#include "shaders/ink_cs.h"
#include "shaders/ink_solid_cs.h"
#include "shaders/light_cs.h"
#include "shaders/paint_cs.h"
#include "shaders/paint_solid_cs.h"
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
constexpr size_t kLevels = 6;  // 縮めた煙の段の数

// 標準偏差が blur（px）のぼかしになる、縮めた煙の段。マイナスは、もとの煙から混ぜていく割合。span は、いちばん細かい段の1画素の大きさ（px）
float level_of(double blur, double span) {
	const double wide = blur / (0.65 * span);  // 段 n は、標準偏差が画素の大きさの0.65倍のぼかしになる
	return f(wide < 1.0 ? std::max(wide, 0.0) - 1.0 : std::min(std::log2(wide), static_cast<double>(kLevels) - 2.0));
}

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
	const auto make = [&](ComPtr<ID3D11ComputeShader>& shader, const auto& open, const auto& solid) {
		return shader || (solver.grid().solid ? device.create_compute(solid, sizeof(solid), shader, error) : device.create_compute(open, sizeof(open), shader, error));
	};
	if (!make(shaders.view, g_view_cs, g_view_solid_cs) || !make(shaders.smoke, g_smoke_cs, g_smoke_solid_cs) || !make(shaders.ink, g_ink_cs, g_ink_solid_cs) || !make(shaders.paint, g_paint_cs, g_paint_solid_cs)) return false;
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

bool Look::open_drawn(Device& device, UINT width, UINT height, std::wstring& error) {
	canvas_ = Canvas::share(device, width, height);
	return canvas_->drawn.texture || device.create_texture(width, height, kColor, canvas_->drawn, error);
}

bool Look::shrink_smoke(Device& device, const FluidState& state, bool tint, std::wstring& error) {
	const Device::Texture& smoke = state.smoke;
	const auto shrink = [&](Chain& to, const Device::Texture& from) {
		return to.prepare(device, std::max(smoke.width / 2, 1u), std::max(smoke.height / 2, 1u), smoke.format, kLevels, error) && shrinker_.fill(device, to, 0, error, from.srv.Get(), smoke.width, smoke.height);
	};
	return shrink(canvas_->smoke, smoke) && (!tint || shrink(canvas_->tint, state.tint));
}

bool Look::draw_smoke(Device& device, Solver& solver, const FluidState& state, const LookParams& params, UINT width, UINT height, Dispatch& pass, std::wstring& error) {
	canvas_ = Canvas::share(device, width, height);
	const Grid& grid = solver.grid();
	const Device::Texture& smoke = state.smoke;
	const double span = 2.0 * std::max(grid.texel_x, grid.texel_y);	 // 縮めた絵の、いちばん細かい段の1画素の大きさ（px）
	// 光と影は煙だけ、にじみと縁のたまりはインクと絵の具だけ
	const bool wet = params.style != Style::Smoke, bleeds = wet && params.bleed > 0.0;
	const double contrast = wet ? 1.0 : params.contrast, softness = wet ? 0.5 : params.softness, shadow = wet ? 0.0 : params.shadow, relief = wet ? 0.0 : params.relief;
	const bool lit = shadow > 0.0 || relief > 0.0, soft = softness > 0.5 || bleeds, shrinks = lit || soft || (wet && params.pool > 0.0);
	const bool soft_tint = soft && state.tint.texture;
	if (shrinks && !shrink_smoke(device, state, soft_tint, error)) return false;
	const float way[2] = { f(std::cos(params.light_direction * kRadian)), f(std::sin(params.light_direction * kRadian)) };
	if (lit) {
		constexpr double kCoarse = 4.0;	 // 光を求める細かさ（px）
		const UINT w = static_cast<UINT>(std::max(std::lround(smoke.width * grid.texel_x / kCoarse), 1L)), h = static_cast<UINT>(std::max(std::lround(smoke.height * grid.texel_y / kCoarse), 1L));
		Device::Texture& light = canvas_->light;
		if ((light.width != w || light.height != h) && !device.create_texture(w, h, kColor, light, error)) return false;
		const float c[8] = { way[0], way[1], f(params.density), f(contrast), f(2.0 * grid.texel_x), f(2.0 * grid.texel_y) };	 // light_cs.hlsl の Light と同じ並び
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

	struct {  // painting.hlsli の Smoke と同じ並び
		float colors[kMaxSources][4];
		float gradient[kMaxStops][4];
		float shadow_color[3], gradient_width;
		float light_color[3], density;
		uint32_t screen[2];
		float light_way[2];
		int32_t coloring, stops;
		float contrast, softness, shadow, relief, exposure, soft_level;
		float absorb, bleed, pool, pool_level;
	} c{};
	static_assert(sizeof(c) == 288);
	const auto put = [](float (&to)[4], const LookParams::Color& color, float w) { to[0] = color.r, to[1] = color.g, to[2] = color.b, to[3] = w; };
	for (size_t k = 0; k < kMaxSources; k++)
		solver.has_color(k) ? put(c.colors[k], { 0.0f, 0.0f, 0.0f }, 1.0f) : put(c.colors[k], params.colors[k], 0.0f);  // 絵の色を使う発生源の色は、state.tint にある
	c.stops = std::clamp(params.stops, 1, kMaxStops);
	for (size_t i = 0; i < static_cast<size_t>(c.stops); i++) put(c.gradient[i], params.gradient[i].color, params.gradient[i].at);
	const LookParams::Color &dark = params.shadow_color, &bright = params.light_color;
	const float strength = wet ? 1.0f : f(params.light_strength);
	c.shadow_color[0] = lit ? dark.r : bright.r * strength, c.shadow_color[1] = lit ? dark.g : bright.g * strength, c.shadow_color[2] = lit ? dark.b : bright.b * strength;
	c.light_color[0] = bright.r * strength, c.light_color[1] = bright.g * strength, c.light_color[2] = bright.b * strength;
	c.gradient_width = f(std::max(params.gradient_width, 1e-3));
	c.density = f(params.density);
	c.screen[0] = width;
	c.screen[1] = height;
	c.light_way[0] = way[0], c.light_way[1] = way[1];
	c.coloring = static_cast<int32_t>(params.coloring);
	c.contrast = f(contrast);
	c.softness = f(softness);
	c.shadow = f(shadow);
	c.relief = f(relief);
	c.exposure = f(params.exposure);
	constexpr double kSoftest = 10.0, kBleeding = 5.0, kEdge = 6.0;  // 縁の柔らかさ100、にじみ100の、標準偏差（px）。色がたまる縁の幅
	c.soft_level = level_of(wet ? params.bleed * kBleeding : (softness - 0.5) * 2.0 * kSoftest, span);
	c.pool_level = level_of(kEdge, span);
	c.absorb = f(params.absorb);
	c.bleed = f(params.bleed);
	c.pool = f(params.pool);
	ComPtr<ID3D11Buffer> constants;
	if (!device.create_constants(&c, sizeof(c), constants, error)) return false;

	const bool glows = params.glow > 0.0;
	ID3D11UnorderedAccessView* const last = pass.output;
	if (glows) {
		if (!open_drawn(device, width, height, error)) return false;
		pass.output = canvas_->drawn.uav.Get();
	}
	const Shaders& shaders = shaders_[grid.solid ? 1 : 0];
	pass.shader = (params.style == Style::Ink ? shaders.ink : params.style == Style::Paint ? shaders.paint : shaders.smoke).Get();
	pass.constants[2] = constants.Get();
	pass.inputs = { smoke.srv.Get(), state.tint.srv.Get() };
	solver.add_things(pass);
	pass.pictures = { shrinks ? canvas_->smoke.srv.Get() : nullptr, soft_tint ? canvas_->tint.srv.Get() : nullptr, lit ? canvas_->light.srv.Get() : nullptr,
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

	// 「絵を出し続ける」のにじみは、流れた色の全部に付ける。でなければ、絵を描いたあとで、元の位置から離れた所に付ける（bleed_cs.hlsl）
	constexpr double kBleeding = 12.0;	// にじみ100%の標準偏差（px）
	const bool bleeds = dye && look.bleed > 0.0, bleeds_after = !dye && !flow_map && look.bleed > 0.0 && look.restore < 1.0;
	if (bleeds) {
		canvas_ = Canvas::share(device, d.Width, d.Height);
		if (!shrink_smoke(device, state, true, error)) return false;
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
		float edge, bleed, bleed_level, unused[2];
	} c{ { { f(back.xx), f(back.xy), f(back.dx + look.width * 0.5), 0.0f }, { f(back.yx), f(back.yy), f(back.dy + look.height * 0.5), 0.0f } },
		 { f(d.Width * 0.5 + look.pose.x), f(d.Height * 0.5 + look.pose.y) },
		 { d.Width, d.Height },
		 { look.width, look.height },
		 f(look.restore),
		 f(look.left),
		 flow_map && !dye ? 1u : 0u,
		 look.goes_on ? 1u : 0u,
		 static_cast<uint32_t>(dye ? 1 : small_.levels.size()),
		 f(look.edge),
		 f(look.bleed),
		 level_of(look.bleed * kBleeding, 2.0 * std::max(solver.grid().texel_x, solver.grid().texel_y)),
		 {} };
	static_assert(sizeof(c) == 96);
	ComPtr<ID3D11Buffer> constants;
	if (!device.create_constants(&c, sizeof(c), constants, error)) return false;
	pass.constants[2] = constants.Get();
	pass.shader = shader.Get();
	if (dye) pass.inputs = { state.smoke.srv.Get(), state.tint.srv.Get(), look.picture };
	else pass.inputs = { home->srv.Get(), nullptr, small_.srv.Get() };
	solver.add_things(pass);
	if (bleeds) pass.pictures = { canvas_->smoke.srv.Get(), canvas_->tint.srv.Get() };
	ID3D11UnorderedAccessView* const last = pass.output;
	if (bleeds_after) {
		if (!open_drawn(device, d.Width, d.Height, error)) return false;
		pass.output = canvas_->drawn.uav.Get();
	}
	run(device, pass);
	if (bleeds_after) {
		const Device::Texture& drawn = canvas_->drawn;
		Chain& chain = canvas_->bright;
		if (!chain.prepare(device, std::max(d.Width / 2, 1u), std::max(d.Height / 2, 1u), kColor, 10, error) || !shrinker_.fill(device, chain, 0, error, drawn.srv.Get(), d.Width, d.Height)) return false;
		const struct {	// bleed_cs.hlsl の Bleed と同じ並び
			uint32_t screen[2];
			float bleed, keep;
		} b{ { d.Width, d.Height }, f(look.bleed), f(1.0 - look.restore) };
		if (!bleed_ && !device.create_compute(g_bleed_cs, sizeof(g_bleed_cs), bleed_, error)) return false;
		if (!device.create_constants(&b, sizeof(b), constants, error)) return false;
		Dispatch spread;
		spread.shader = bleed_.Get();
		spread.constants[2] = constants.Get();
		spread.output = last;
		spread.groups_x = pass.groups_x;
		spread.groups_y = pass.groups_y;
		solver.add_things(spread);
		spread.inputs = { drawn.srv.Get(), home->srv.Get(), chain.srv.Get() };
		run(device, spread);
	}
	finish(device, target);
	return true;
}

} // namespace f2d::sim

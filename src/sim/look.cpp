#include "sim/look.h"

#include <algorithm>
#include <bit>
#include <cstdint>

#include "core/sheet.h"
#include "shaders/home_cs.h"
#include "shaders/sheet_cs.h"
#include "shaders/smoke_cs.h"
#include "shaders/smoke_solid_cs.h"
#include "shaders/view_cs.h"
#include "shaders/view_solid_cs.h"

namespace f2d::sim {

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
	ComPtr<ID3D11Buffer> constants;
	Dispatch pass;
	if (!open_target(device, target, pass, error)) return false;
	struct {  // smoke_cs.hlsl の Smoke、view_cs.hlsl の View と同じ並び
		float colors[kMaxSources][4];
		uint32_t screen[2];
		union {
			float density;
			uint32_t view;
		};
		uint32_t unused;
	} c{};
	static_assert(sizeof(c) == 80);
	for (size_t k = 0; k < kMaxSources; k++) {
		c.colors[k][0] = params.colors[k].r;
		c.colors[k][1] = params.colors[k].g;
		c.colors[k][2] = params.colors[k].b;
		if (solver.has_color(k)) std::fill_n(c.colors[k], 3, 0.0f);	 // 色は state.tint にある
	}
	c.screen[0] = d.Width;
	c.screen[1] = d.Height;
	if (view == View::Result) c.density = static_cast<float>(params.density);
	else c.view = static_cast<uint32_t>(view);
	if (!device.create_constants(&c, sizeof(c), constants, error)) return false;
	if (view == View::Result) {
		pass.shader = shaders.smoke.Get();
		pass.inputs = { state.smoke.srv.Get(), state.tint.srv.Get() };
	} else {
		pass.shader = shaders.view.Get();
		pass.inputs = { state.velocity.srv.Get(), state.heat.srv.Get(), view == View::Pressure ? solver.next_pressure(device, state).srv.Get() : nullptr };
	}
	pass.constants[2] = constants.Get();
	solver.add_things(pass);
	run(device, pass);
	finish(device, target);
	return true;
}

bool Look::shrink(Device& device, const SheetLook& look, std::wstring& error) {
	D3D11_SHADER_RESOURCE_VIEW_DESC v{};
	look.picture->GetDesc(&v);
	if (small_.width != look.width || small_.height != look.height || small_.format != v.Format) {
		D3D11_TEXTURE2D_DESC d{};
		d.Width = look.width;
		d.Height = look.height;
		d.ArraySize = 1;  // 段の数は0：1画素になるまで
		d.Format = v.Format;
		d.SampleDesc.Count = 1;
		d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
		d.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
		small_ = {};
		HRESULT hr = device.device()->CreateTexture2D(&d, nullptr, &small_.texture);
		if (SUCCEEDED(hr)) hr = device.device()->CreateShaderResourceView(small_.texture.Get(), nullptr, &small_.srv);
		if (FAILED(hr)) {
			small_ = {};
			error = hr_text(L"縮めた絵を作れない", hr);
			return false;
		}
		small_.width = look.width;
		small_.height = look.height;
		small_.format = v.Format;
	}
	ComPtr<ID3D11Resource> from;
	look.picture->GetResource(&from);
	device.context()->CopySubresourceRegion(small_.texture.Get(), 0, 0, 0, 0, from.Get(), 0, nullptr);
	device.context()->GenerateMips(small_.srv.Get());
	return true;
}

bool Look::draw_sheet(Device& device, Solver& solver, const FluidState& state, const SheetLook& look, bool flow_map, ID3D11Texture2D* target, std::wstring& error) {
	if (generation_ != device.generation()) {
		*this = Look{};
		generation_ = device.generation();
	}
	if ((!home_shader_ || !sheet_) && !(device.create_compute(g_home_cs, sizeof(g_home_cs), home_shader_, error) && device.create_compute(g_sheet_cs, sizeof(g_sheet_cs), sheet_, error))) return false;
	D3D11_TEXTURE2D_DESC d{};
	target->GetDesc(&d);
	if ((home_.width != d.Width + 1 || home_.height != d.Height + 1) && !device.create_texture(d.Width + 1, d.Height + 1, DXGI_FORMAT_R32G32B32A32_FLOAT, home_, error)) return false;
	if (!shrink(device, look, error)) return false;
	Dispatch find;
	solver.add_things(find);
	find.shader = home_shader_.Get();
	find.inputs = { nullptr, state.warp.srv.Get() };
	find.output = home_.uav.Get();
	find.groups_x = groups_of(home_.width);
	find.groups_y = groups_of(home_.height);
	run(device, find);

	Dispatch pass;
	if (!open_target(device, target, pass, error)) return false;
	const auto f = [](double v) { return static_cast<float>(v); };
	const Affine back = placed(look.pose, d.Width, d.Height).inverse();
	const struct {	// sheet_cs.hlsl の Cloth と同じ並び
		float to_picture[2][4];
		float middle[2];
		uint32_t screen[2], pixels[2];
		float restore, left;
		uint32_t kind, goes_on, levels;
		float unused;
	} c{ { { f(back.xx), f(back.xy), f(back.dx + look.width * 0.5), 0.0f }, { f(back.yx), f(back.yy), f(back.dy + look.height * 0.5), 0.0f } },
		 { f(d.Width * 0.5 + look.pose.x), f(d.Height * 0.5 + look.pose.y) },
		 { d.Width, d.Height },
		 { look.width, look.height },
		 f(look.restore),
		 f(look.left),
		 flow_map ? 1u : 0u,
		 look.goes_on ? 1u : 0u,
		 static_cast<uint32_t>(std::bit_width(std::max(look.width, look.height))),
		 0.0f };
	static_assert(sizeof(c) == 80);
	ComPtr<ID3D11Buffer> constants;
	if (!device.create_constants(&c, sizeof(c), constants, error)) return false;
	pass.constants[2] = constants.Get();
	solver.add_things(pass);
	pass.shader = sheet_.Get();
	pass.inputs = { home_.srv.Get(), nullptr, small_.srv.Get() };
	run(device, pass);
	finish(device, target);
	return true;
}

} // namespace f2d::sim

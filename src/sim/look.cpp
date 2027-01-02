#include "sim/look.h"

#include <algorithm>
#include <bit>
#include <cstdint>

#include "core/sheet.h"
#include "shaders/halve_cs.h"
#include "shaders/home_cs.h"
#include "shaders/sheet_cs.h"
#include "shaders/sheet_dye_cs.h"
#include "shaders/sheet_dye_solid_cs.h"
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
	if (!halve_ && !device.create_compute(g_halve_cs, sizeof(g_halve_cs), halve_, error)) return false;
	if (small_.width != look.width || small_.height != look.height || small_.format != v.Format) {
		D3D11_TEXTURE2D_DESC d{};
		d.Width = look.width;
		d.Height = look.height;
		d.ArraySize = 1;  // 段の数は0：1画素になるまで
		d.Format = v.Format;
		d.SampleDesc.Count = 1;
		d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
		small_ = {};
		levels_.clear();
		ID3D11Device* const d3d = device.device();
		HRESULT hr = d3d->CreateTexture2D(&d, nullptr, &small_.texture);
		if (SUCCEEDED(hr)) hr = d3d->CreateShaderResourceView(small_.texture.Get(), nullptr, &small_.srv);
		for (UINT i = 0, w = look.width, h = look.height; SUCCEEDED(hr); i++, w = std::max(w / 2, 1u), h = std::max(h / 2, 1u)) {
			D3D11_SHADER_RESOURCE_VIEW_DESC read{};
			read.Format = v.Format;
			read.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
			read.Texture2D.MostDetailedMip = i;
			read.Texture2D.MipLevels = 1;
			D3D11_UNORDERED_ACCESS_VIEW_DESC write{};
			write.Format = v.Format;
			write.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
			write.Texture2D.MipSlice = i;
			Level& level = levels_.emplace_back(Level{ w, h, nullptr, nullptr });
			hr = d3d->CreateShaderResourceView(small_.texture.Get(), &read, &level.srv);
			if (SUCCEEDED(hr)) hr = d3d->CreateUnorderedAccessView(small_.texture.Get(), &write, &level.uav);
			if (w == 1 && h == 1) break;
		}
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
	for (size_t i = 1; i < levels_.size(); i++) {
		const Level &large = levels_[i - 1], &half = levels_[i];
		const uint32_t sizes[4] = { large.width, large.height, half.width, half.height };  // halve_cs.hlsl の Halve と同じ並び
		ComPtr<ID3D11Buffer> constants;
		if (!device.create_constants(sizes, sizeof(sizes), constants, error)) return false;
		Dispatch pass;
		pass.shader = halve_.Get();
		pass.constants[2] = constants.Get();
		pass.inputs[0] = large.srv.Get();
		pass.output = half.uav.Get();
		pass.groups_x = groups_of(half.width);
		pass.groups_y = groups_of(half.height);
		run(device, pass);
	}
	return true;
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
		if (!home || !shrink(device, look, error)) return false;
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
	const auto f = [](double v) { return static_cast<float>(v); };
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
		 static_cast<uint32_t>(std::bit_width(std::max(look.width, look.height))),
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

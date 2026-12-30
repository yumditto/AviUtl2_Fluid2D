#include "sim/look.h"

#include <algorithm>
#include <cstdint>

#include "shaders/smoke_cs.h"
#include "shaders/view_cs.h"

namespace f2d::sim {

bool Look::draw(Device& device, Solver& solver, const FluidState& state, View view, const LookParams& params, ID3D11Texture2D* target, std::wstring& error) {
	if (generation_ != device.generation()) {
		*this = Look{};
		if (!device.create_compute(g_view_cs, sizeof(g_view_cs), view_, error) || !device.create_compute(g_smoke_cs, sizeof(g_smoke_cs), smoke_, error)) return false;
		generation_ = device.generation();
	}
	D3D11_TEXTURE2D_DESC d{};
	target->GetDesc(&d);
	const bool direct = (d.BindFlags & D3D11_BIND_UNORDERED_ACCESS) != 0;
	ComPtr<ID3D11UnorderedAccessView> output;
	if (direct) {
		const HRESULT hr = device.device()->CreateUnorderedAccessView(target, nullptr, &output);
		if (FAILED(hr)) {
			error = hr_text(L"本体の画像に書けない", hr);
			return false;
		}
	} else {
		if ((own_.width != d.Width || own_.height != d.Height || own_.format != d.Format) && !device.create_texture(d.Width, d.Height, d.Format, own_, error)) return false;
		output = own_.uav;
	}
	ComPtr<ID3D11Buffer> constants;
	Dispatch pass;
	pass.output = output.Get();
	pass.groups_x = groups_of(d.Width);
	pass.groups_y = groups_of(d.Height);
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
		pass.shader = smoke_.Get();
		pass.inputs = { state.smoke.srv.Get(), state.tint.srv.Get() };
	} else {
		pass.shader = view_.Get();
		pass.inputs = { state.velocity.srv.Get(), state.heat.srv.Get(), view == View::Pressure ? solver.next_pressure(device, state).srv.Get() : nullptr };
	}
	pass.constants = { solver.constants(), solver.sources(), constants.Get() };
	pass.pictures = solver.pictures();
	run(device, pass);
	if (!direct) device.context()->CopyResource(target, own_.texture.Get());
	return true;
}

} // namespace f2d::sim

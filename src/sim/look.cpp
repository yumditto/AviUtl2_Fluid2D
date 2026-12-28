#include "sim/look.h"

#include <algorithm>
#include <cstdint>
#include <iterator>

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
	if (view == View::Result) {
		struct {
			float colors[4][4];
			uint32_t size[2];
			float density, unused;
		} c{};
		std::copy(std::begin(params.color), std::end(params.color), c.colors[0]);
		c.size[0] = d.Width;
		c.size[1] = d.Height;
		c.density = static_cast<float>(params.density);
		static_assert(sizeof(c) == 80);
		if (!device.create_constants(&c, sizeof(c), constants, error)) return false;
		pass.shader = smoke_.Get();
		pass.inputs = { state.smoke.srv.Get() };
	} else {
		const uint32_t c[4] = { d.Width, d.Height, static_cast<uint32_t>(view), 0 };
		if (!device.create_constants(c, sizeof(c), constants, error)) return false;
		pass.shader = view_.Get();
		pass.inputs = { state.velocity.srv.Get(), state.heat.srv.Get(), view == View::Pressure ? solver.next_pressure(device, state).srv.Get() : nullptr };
	}
	pass.constants = { solver.constants(), constants.Get() };
	run(device, pass);
	if (!direct) device.context()->CopyResource(target, own_.texture.Get());
	return true;
}

} // namespace f2d::sim

#include "sim/look.h"

#include <cstdint>

#include "shaders/view_cs.h"

namespace f2d::sim {

bool Look::draw(Device& device, Solver& solver, const FluidState& state, View view, ID3D11Texture2D* target, std::wstring& error) {
	if (generation_ != device.generation()) {
		*this = Look{};
		if (!device.create_compute(g_view_cs, sizeof(g_view_cs), view_, error)) return false;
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
	const uint32_t c[4] = { d.Width, d.Height, static_cast<uint32_t>(view), 0 };
	ComPtr<ID3D11Buffer> constants;
	if (!device.create_constants(c, sizeof(c), constants, error)) return false;
	ID3D11ShaderResourceView* const pressure = view == View::Pressure ? solver.next_pressure(device, state).srv.Get() : nullptr;
	run(device, { view_.Get(), { solver.constants(), constants.Get() }, { state.velocity.srv.Get(), state.heat.srv.Get(), pressure }, output.Get(),
				  groups_of(d.Width), groups_of(d.Height) });
	if (!direct) device.context()->CopyResource(target, own_.texture.Get());
	return true;
}

} // namespace f2d::sim

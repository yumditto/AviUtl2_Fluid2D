#include "sim/painter.h"

#include <cstdint>
#include <cstring>

#include "core/half.h"
#include "shaders/count_cs.h"
#include "shaders/fill_cs.h"

namespace f2d::sim {

namespace {
constexpr UINT kGroup = 8;	// シェーダーの numthreads
constexpr UINT groups(UINT pixels) { return (pixels + kGroup - 1) / kGroup; }
} // namespace

bool Painter::can_write(ID3D11Texture2D* target) {
	D3D11_TEXTURE2D_DESC d{};
	target->GetDesc(&d);
	return (d.BindFlags & D3D11_BIND_UNORDERED_ACCESS) != 0;
}

bool Painter::fill(Device& device, ID3D11Texture2D* target, const float color[4], Handover how, std::wstring& error) {
	if (generation_ != device.generation()) {
		*this = Painter{};
		if (!device.create_compute(g_fill_cs, sizeof(g_fill_cs), shader_, error)) return false;
		generation_ = device.generation();
	}
	D3D11_TEXTURE2D_DESC d{};
	target->GetDesc(&d);
	ComPtr<ID3D11UnorderedAccessView> uav;
	if (how == Handover::Direct) {
		const HRESULT hr = device.device()->CreateUnorderedAccessView(target, nullptr, &uav);
		if (FAILED(hr)) {
			error = hr_text(L"本体の画像に直接書けない", hr);
			return false;
		}
	} else {
		if (own_.width != d.Width || own_.height != d.Height || own_.format != d.Format) {
			if (!device.create_texture(d.Width, d.Height, d.Format, own_, error)) return false;
		}
		uav = own_.uav;
	}
	struct {
		float color[4];
		uint32_t size[2];
		uint32_t unused[2];
	} params = { { color[0], color[1], color[2], color[3] }, { d.Width, d.Height }, { 0, 0 } };
	static_assert(sizeof(params) % 16 == 0);
	if (!run(device, { shader_.Get(), &params, sizeof(params), uav.Get(), groups(d.Width), groups(d.Height) }, error)) return false;
	if (how == Handover::Copy) device.context()->CopyResource(target, own_.texture.Get());
	return true;
}

bool Counter::step(Device& device, float& value, std::wstring& error) {
	if (generation_ != device.generation()) {
		*this = Counter{};
		if (!device.create_compute(g_count_cs, sizeof(g_count_cs), shader_, error)) return false;
		if (!device.create_texture(kGroup, kGroup, DXGI_FORMAT_R32_FLOAT, value_, error)) return false;
		const float zero[4] = {};
		device.context()->ClearUnorderedAccessViewFloat(value_.uav.Get(), zero);
		generation_ = device.generation();
	}
	if (!run(device, { shader_.Get(), nullptr, 0, value_.uav.Get(), 1, 1 }, error)) return false;
	expected_++;
	float pixel[4];
	if (!read_pixel(device, value_.texture.Get(), 0, 0, pixel, error)) return false;
	value = pixel[0];
	return true;
}

bool read_pixel(Device& device, ID3D11Texture2D* texture, UINT x, UINT y, float out[4], std::wstring& error) {
	D3D11_TEXTURE2D_DESC d{};
	texture->GetDesc(&d);
	const DXGI_FORMAT format = d.Format;
	d.Width = d.Height = d.MipLevels = d.ArraySize = 1;
	d.Usage = D3D11_USAGE_STAGING;
	d.BindFlags = 0;
	d.MiscFlags = 0;
	d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ComPtr<ID3D11Texture2D> staging;
	HRESULT hr = device.device()->CreateTexture2D(&d, nullptr, &staging);
	if (FAILED(hr)) {
		error = hr_text(L"読み戻し用の画像を作れない", hr);
		return false;
	}
	const D3D11_BOX box{ x, y, 0, x + 1, y + 1, 1 };
	device.context()->CopySubresourceRegion(staging.Get(), 0, 0, 0, 0, texture, 0, &box);
	D3D11_MAPPED_SUBRESOURCE m{};
	hr = device.context()->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m);
	if (FAILED(hr)) {
		error = hr_text(L"読み戻せない", hr);
		return false;
	}
	bool ok = true;
	out[0] = out[1] = out[2] = out[3] = 0.0f;
	if (format == DXGI_FORMAT_R32_FLOAT) {
		std::memcpy(out, m.pData, sizeof(float));
	} else if (format == DXGI_FORMAT_R16G16B16A16_FLOAT) {
		uint16_t h[4];
		std::memcpy(h, m.pData, sizeof(h));
		for (int c = 0; c < 4; c++) out[c] = half_to_float(h[c]);
	} else if (format == DXGI_FORMAT_R8G8B8A8_UNORM) {
		uint8_t b[4];
		std::memcpy(b, m.pData, sizeof(b));
		for (int c = 0; c < 4; c++) out[c] = b[c] / 255.0f;
	} else {
		error = L"読み戻しに対応していない形式";
		ok = false;
	}
	device.context()->Unmap(staging.Get(), 0);
	return ok;
}

} // namespace f2d::sim

#include "sim/readback.h"

#include <cstdint>
#include <cstring>

#include "core/half.h"

namespace f2d::sim {

bool read_texture(Device& device, ID3D11Texture2D* texture, Pixels& out, std::wstring& error) {
	D3D11_TEXTURE2D_DESC d{};
	texture->GetDesc(&d);
	UINT channels = 0;
	bool half = false;
	switch (d.Format) {
	case DXGI_FORMAT_R32_FLOAT: channels = 1; break;
	case DXGI_FORMAT_R32G32_FLOAT: channels = 2; break;
	case DXGI_FORMAT_R32G32B32A32_FLOAT: channels = 4; break;
	case DXGI_FORMAT_R16G16_FLOAT: channels = 2, half = true; break;
	case DXGI_FORMAT_R16G16B16A16_FLOAT: channels = 4, half = true; break;
	default: error = L"読み戻しに対応していない形式"; return false;
	}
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
	device.context()->CopyResource(staging.Get(), texture);
	D3D11_MAPPED_SUBRESOURCE m{};
	hr = device.context()->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m);
	if (FAILED(hr)) {
		error = hr_text(L"読み戻せない", hr);
		return false;
	}
	out.width = d.Width;
	out.height = d.Height;
	out.channels = channels;
	const size_t row = static_cast<size_t>(d.Width) * channels;
	out.values.resize(row * d.Height);
	for (UINT y = 0; y < d.Height; y++) {
		const auto* src = static_cast<const char*>(m.pData) + static_cast<size_t>(y) * m.RowPitch;
		float* dst = out.values.data() + y * row;
		if (half) {
			for (size_t i = 0; i < row; i++) {
				uint16_t h;
				std::memcpy(&h, src + i * 2, 2);
				dst[i] = half_to_float(h);
			}
		} else {
			std::memcpy(dst, src, row * 4);
		}
	}
	device.context()->Unmap(staging.Get(), 0);
	return true;
}

} // namespace f2d::sim

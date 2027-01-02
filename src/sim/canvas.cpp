#include "sim/canvas.h"

#include <algorithm>
#include <cstdint>

#include "shaders/halve_cs.h"

namespace f2d::sim {

bool Chain::prepare(Device& device, UINT width, UINT height, DXGI_FORMAT wanted, size_t most, std::wstring& error) {
	size_t count = 1;
	while (count < most && (width >> count || height >> count)) count++;
	if (texture && levels.front().width == width && levels.front().height == height && levels.size() == count && format == wanted) return true;
	*this = {};
	D3D11_TEXTURE2D_DESC d{};
	d.Width = width;
	d.Height = height;
	d.MipLevels = static_cast<UINT>(count);
	d.ArraySize = 1;
	d.Format = wanted;
	d.SampleDesc.Count = 1;
	d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
	ID3D11Device* const d3d = device.device();
	HRESULT hr = d3d->CreateTexture2D(&d, nullptr, &texture);
	if (SUCCEEDED(hr)) hr = d3d->CreateShaderResourceView(texture.Get(), nullptr, &srv);
	for (size_t i = 0; SUCCEEDED(hr) && i < count; i++) {
		D3D11_SHADER_RESOURCE_VIEW_DESC read{};
		read.Format = wanted;
		read.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
		read.Texture2D.MostDetailedMip = static_cast<UINT>(i);
		read.Texture2D.MipLevels = 1;
		D3D11_UNORDERED_ACCESS_VIEW_DESC write{};
		write.Format = wanted;
		write.ViewDimension = D3D11_UAV_DIMENSION_TEXTURE2D;
		write.Texture2D.MipSlice = static_cast<UINT>(i);
		Level& level = levels.emplace_back(Level{ std::max(width >> i, 1u), std::max(height >> i, 1u), nullptr, nullptr });
		hr = d3d->CreateShaderResourceView(texture.Get(), &read, &level.srv);
		if (SUCCEEDED(hr)) hr = d3d->CreateUnorderedAccessView(texture.Get(), &write, &level.uav);
	}
	if (FAILED(hr)) {
		*this = {};
		error = hr_text(L"縮めた絵を作れない", hr);
		return false;
	}
	format = wanted;
	return true;
}

bool Shrinker::fill(Device& device, Chain& chain, size_t first, std::wstring& error, ID3D11ShaderResourceView* from, UINT width, UINT height) {
	if (!shader_ && !device.create_compute(g_halve_cs, sizeof(g_halve_cs), shader_, error)) return false;
	for (size_t i = first; i < chain.levels.size(); i++) {
		const Chain::Level& half = chain.levels[i];
		if (i > 0) {
			from = chain.levels[i - 1].srv.Get();
			width = chain.levels[i - 1].width;
			height = chain.levels[i - 1].height;
		}
		const uint32_t sizes[4] = { width, height, half.width, half.height };  // halve_cs.hlsl の Halve と同じ並び
		ComPtr<ID3D11Buffer> constants;
		if (!device.create_constants(sizes, sizeof(sizes), constants, error)) return false;
		Dispatch pass;
		pass.shader = shader_.Get();
		pass.constants[2] = constants.Get();
		pass.inputs[0] = from;
		pass.output = half.uav.Get();
		pass.groups_x = groups_of(half.width);
		pass.groups_y = groups_of(half.height);
		run(device, pass);
	}
	return true;
}

std::shared_ptr<Canvas> Canvas::share(Device& device, UINT width, UINT height) {
	static std::vector<std::weak_ptr<Canvas>> all;	// 使う物がなくなったら消える
	std::erase_if(all, [](const auto& c) { return c.expired(); });
	for (const auto& c : all)
		if (auto found = c.lock(); found && found->generation_ == device.generation() && found->width_ == width && found->height_ == height) return found;
	auto made = std::make_shared<Canvas>();
	made->generation_ = device.generation();
	made->width_ = width;
	made->height_ = height;
	all.push_back(made);
	return made;
}

} // namespace f2d::sim

#include "sim/device.h"

#include <cstdio>
#include <iterator>
#include <utility>

namespace f2d::sim {

std::wstring hr_text(const wchar_t* what, HRESULT hr) {
	wchar_t buffer[256];
	std::swprintf(buffer, std::size(buffer), L"%ls 0x%08lx", what, static_cast<unsigned long>(hr));
	return buffer;
}

void Device::reset() {
	state_.Reset();
	context1_.Reset();
	context_.Reset();
	device_.Reset();
}

bool Device::attach(ID3D11Device* device, std::wstring& error) {
	if (!device) {
		error = L"デバイスがない";
		return false;
	}
	if (device_.Get() == device) return true;
	reset();
	if (device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) {
		error = L"GPUが Direct3D 11.0 に対応していない";
		return false;
	}
	ComPtr<ID3D11Device1> device1;
	HRESULT hr = device->QueryInterface(IID_PPV_ARGS(&device1));
	if (FAILED(hr)) {
		error = hr_text(L"ID3D11Device1", hr);
		return false;
	}
	ComPtr<ID3D11DeviceContext> context;
	device->GetImmediateContext(&context);
	ComPtr<ID3D11DeviceContext1> context1;
	hr = context.As(&context1);
	if (FAILED(hr)) {
		error = hr_text(L"ID3D11DeviceContext1", hr);
		return false;
	}
	// 本体のデバイスが SINGLETHREADED で作られていれば合わせる（合わせないと失敗する）
	const UINT flags = (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED)
						   ? static_cast<UINT>(D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED)
						   : 0u;
	const D3D_FEATURE_LEVEL level = device->GetFeatureLevel();
	ComPtr<ID3DDeviceContextState> state;
	hr = device1->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), nullptr, &state);
	if (FAILED(hr)) {
		error = hr_text(L"CreateDeviceContextState", hr);
		return false;
	}
	device_ = device;
	context_ = std::move(context);
	context1_ = std::move(context1);
	state_ = std::move(state);
	generation_++;
	return true;
}

bool Device::create_compute(const void* code, size_t size, ComPtr<ID3D11ComputeShader>& out, std::wstring& error) const {
	const HRESULT hr = device_->CreateComputeShader(code, size, nullptr, &out);
	if (FAILED(hr)) error = hr_text(L"CreateComputeShader", hr);
	return SUCCEEDED(hr);
}

bool Device::create_texture(UINT width, UINT height, DXGI_FORMAT format, Texture& out, std::wstring& error, Place place) const {
	D3D11_TEXTURE2D_DESC d{};
	d.Width = width;
	d.Height = height;
	d.MipLevels = 1;
	d.ArraySize = 1;
	d.Format = format;
	d.SampleDesc.Count = 1;
	if (place == Place::Vram) {
		d.Usage = D3D11_USAGE_DEFAULT;
		d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS;
	} else {
		d.Usage = D3D11_USAGE_STAGING;
		d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	}
	Texture t;
	HRESULT hr = textures_left_ == 0 ? E_OUTOFMEMORY : device_->CreateTexture2D(&d, nullptr, &t.texture);
	if (textures_left_ > 0) textures_left_--;
	if (place == Place::Vram) {
		if (SUCCEEDED(hr)) hr = device_->CreateShaderResourceView(t.texture.Get(), nullptr, &t.srv);
		if (SUCCEEDED(hr)) hr = device_->CreateUnorderedAccessView(t.texture.Get(), nullptr, &t.uav);
	}
	if (FAILED(hr)) {
		error = hr_text(L"テクスチャを作れない", hr);
		return false;
	}
	t.width = width;
	t.height = height;
	t.format = format;
	out = std::move(t);
	return true;
}

bool Device::create_constants(const void* data, UINT size, ComPtr<ID3D11Buffer>& out, std::wstring& error) const {
	D3D11_BUFFER_DESC d{};
	d.ByteWidth = size;
	d.Usage = D3D11_USAGE_IMMUTABLE;
	d.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
	const D3D11_SUBRESOURCE_DATA init{ data, 0, 0 };
	ComPtr<ID3D11Buffer> buffer;
	const HRESULT hr = device_->CreateBuffer(&d, &init, &buffer);
	if (FAILED(hr)) {
		error = hr_text(L"定数バッファを作れない", hr);
		return false;
	}
	out = std::move(buffer);
	return true;
}

StateScope::StateScope(Device& device) : device_(device) { device_.context1_->SwapDeviceContextState(device_.state_.Get(), &host_); }

StateScope::~StateScope() {
	device_.context_->ClearState();	 // 自前の状態に本体の画像を残さない（消えるのは自前の状態だけ）
	device_.context1_->SwapDeviceContextState(host_.Get(), nullptr);
}

void run(Device& device, const Dispatch& d) {
	ID3D11DeviceContext* context = device.context();
	context->CSSetShader(d.shader, nullptr, 0);
	context->CSSetConstantBuffers(0, static_cast<UINT>(d.constants.size()), d.constants.data());
	context->CSSetShaderResources(0, static_cast<UINT>(d.inputs.size()), d.inputs.data());
	context->CSSetUnorderedAccessViews(0, 1, &d.output, nullptr);
	context->Dispatch(d.groups_x, d.groups_y, 1);
	ID3D11UnorderedAccessView* const no_output = nullptr;
	const decltype(d.inputs) no_inputs{};
	context->CSSetUnorderedAccessViews(0, 1, &no_output, nullptr);
	context->CSSetShaderResources(0, static_cast<UINT>(no_inputs.size()), no_inputs.data());
}

} // namespace f2d::sim

// 計算シェーダーのテスト。GPUのない所でも動くように、ソフトウェアのデバイス（WARP）を使う
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#include "sim/painter.h"
#include "sim/state_check.h"

using namespace f2d::sim;

namespace {

int g_failed = 0, g_passed = 0;

#define CHECK(condition)                                                     \
	do {                                                                     \
		if (condition) {                                                     \
			g_passed++;                                                      \
		} else {                                                             \
			g_failed++;                                                      \
			std::fprintf(stderr, "NG: %s:%d %s\n", __FILE__, __LINE__, #condition); \
		}                                                                    \
	} while (0)

ComPtr<ID3D11Device> create_device() {
	ComPtr<ID3D11Device> device;
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
	const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device, nullptr, nullptr);
	if (FAILED(hr)) std::fprintf(stderr, "%ls\n", hr_text(L"D3D11CreateDevice", hr).c_str());
	return device;
}

ComPtr<ID3D11Texture2D> create_image(ID3D11Device* device, UINT width, UINT height, UINT bind) {
	D3D11_TEXTURE2D_DESC d{};
	d.Width = width;
	d.Height = height;
	d.MipLevels = d.ArraySize = 1;
	d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;	// 本体のオブジェクトの画像と同じ形式
	d.SampleDesc.Count = 1;
	d.BindFlags = bind;
	ComPtr<ID3D11Texture2D> t;
	device->CreateTexture2D(&d, nullptr, &t);
	return t;
}

bool pixel_is(Device& device, ID3D11Texture2D* image, UINT x, UINT y, const float (&want)[4]) {
	float got[4];
	std::wstring error;
	if (!read_pixel(device, image, x, y, got, error)) {
		std::fprintf(stderr, "%ls\n", error.c_str());
		return false;
	}
	return std::equal(got, got + 4, want);
}

void test_fill(ID3D11Device* d3d) {
	Device device;
	Painter painter;
	std::wstring error;
	CHECK(!device.attach(nullptr, error) && !error.empty());
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	// 直接書ける画像と、書けない画像。8で割り切れない大きさも端まで塗る
	const auto writable = create_image(d3d, 101, 37, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS);
	const auto plain = create_image(d3d, 64, 50, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
	CHECK(Painter::can_write(writable.Get()) && !Painter::can_write(plain.Get()));
	const float a[4] = { 0.25f, 0.5f, 4.0f, 1.0f }, b[4] = { 0.0f, 1.0f, 0.0f, 0.5f };
	CHECK(painter.fill(device, writable.Get(), a, Handover::Direct, error));
	CHECK(pixel_is(device, writable.Get(), 0, 0, a) && pixel_is(device, writable.Get(), 100, 36, a));	// 1を超える値も残る
	CHECK(painter.fill(device, writable.Get(), b, Handover::Copy, error));
	CHECK(pixel_is(device, writable.Get(), 100, 36, b));
	CHECK(painter.fill(device, plain.Get(), a, Handover::Copy, error));
	CHECK(pixel_is(device, plain.Get(), 63, 49, a));
}

void test_counter(ID3D11Device* d3d) {
	Device device;
	Counter counter;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const int generation = device.generation();
	bool ok = true;
	for (int i = 1; i <= 5; i++) {	// 描画のたびに状態を入れ替えても、値は残る
		const StateScope scope(device);
		float value = 0.0f;
		ok = ok && counter.step(device, value, error) && value == static_cast<float>(i) && counter.expected() == i;
	}
	CHECK(ok);
	CHECK(device.attach(d3d, error) && device.generation() == generation);
	// 別のデバイスになったら、最初から作り直す
	const auto other = create_device();
	CHECK(device.attach(other.Get(), error) && device.generation() == generation + 1);
	const StateScope scope(device);
	float value = 0.0f;
	CHECK(counter.step(device, value, error) && value == 1.0f);
}

// 本体の描画の状態が、計算の前と後で同じか
void test_state(ID3D11Device* d3d) {
	Device device;
	Painter painter;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	ComPtr<ID3D11DeviceContext> context;
	d3d->GetImmediateContext(&context);
	const auto target = create_image(d3d, 32, 32, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
	const auto image = create_image(d3d, 32, 32, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
	ComPtr<ID3D11RenderTargetView> rtv;
	ComPtr<ID3D11ShaderResourceView> srv;
	CHECK(SUCCEEDED(d3d->CreateRenderTargetView(target.Get(), nullptr, &rtv)));
	CHECK(SUCCEEDED(d3d->CreateShaderResourceView(image.Get(), nullptr, &srv)));
	const D3D11_VIEWPORT viewport{ 1, 2, 30, 29, 0, 1 };
	context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
	context->PSSetShaderResources(0, 1, srv.GetAddressOf());
	context->RSSetViewports(1, &viewport);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);

	StateSnapshot before, after;
	before.capture(context.Get());
	{
		const StateScope scope(device);
		const float color[4] = { 1, 1, 1, 1 };
		CHECK(painter.fill(device, image.Get(), color, Handover::Direct, error));
	}
	after.capture(context.Get());
	const std::wstring same = before.diff(after);
	if (!same.empty()) std::fprintf(stderr, "違う：%ls\n", same.c_str());
	CHECK(same.empty());
	// 変わったときは気づけるか
	ID3D11RenderTargetView* none = nullptr;
	context->OMSetRenderTargets(1, &none, nullptr);
	after.capture(context.Get());
	CHECK(!before.diff(after).empty());
	context->ClearState();
}

} // namespace

int main() {
	const auto device = create_device();
	if (!device) return 1;
	test_fill(device.Get());
	test_counter(device.Get());
	test_state(device.Get());
	std::printf("%d ok, %d failed\n", g_passed, g_failed);
	return g_failed == 0 ? 0 : 1;
}

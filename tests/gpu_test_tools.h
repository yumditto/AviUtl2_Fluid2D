// GPUのテストで分け合う物
#pragma once
#include <d3d11.h>

#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <string>
#include <vector>

#include "core/half.h"
#include "sim/readback.h"
#include "sim/simulation.h"

using namespace f2d;
using namespace f2d::sim;

inline int g_failed = 0, g_passed = 0;

#define CHECK(condition)                                                     \
	do {                                                                     \
		if (condition) {                                                     \
			g_passed++;                                                      \
		} else {                                                             \
			g_failed++;                                                      \
			std::fprintf(stderr, "NG: %s:%d %s\n", __FILE__, __LINE__, #condition); \
		}                                                                    \
	} while (0)

inline bool ok(bool done, const std::wstring& error) {
	if (!done) std::fprintf(stderr, "%ls\n", error.c_str());
	return done;
}

inline ComPtr<ID3D11Texture2D> create_image(ID3D11Device* device, UINT width, UINT height, UINT bind) {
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

inline Pixels read(Device& device, const Device::Texture& t) {
	Pixels p;
	std::wstring error;
	CHECK(ok(read_texture(device, t.texture.Get(), p, error), error));
	return p;
}

// 小さい画面の設定（速く終わるように）
inline Record small_record() {
	Record r;
	r.setup.width = 320;
	r.setup.height = 240;
	r.setup.preroll = 0.0;
	r.frames[0].sources[0].y = 80.0;
	return r;
}

// 渦と乱れをなくす（式のとおりの流れか、左右で同じかなどを見るとき）
inline Record& calm(Record& r) {
	for (FrameParams& p : r.frames) p.swirl = p.turbulence = 0.0;
	return r;
}

// 端の扱い（左・上・右・下）
inline constexpr Borders kWalls{ Border::Wall, Border::Wall, Border::Wall, Border::Wall }, kLoops{ Border::Loop, Border::Loop, Border::Loop, Border::Loop },
	kFloor{ Border::Open, Border::Open, Border::Open, Border::Wall }, kTunnel{ Border::Loop, Border::Wall, Border::Loop, Border::Open },
	kCup{ Border::Wall, Border::Open, Border::Wall, Border::Wall };

struct Saved {
	std::vector<float> velocity, heat, smoke;
	bool operator==(const Saved&) const = default;
};
inline Saved save(Device& device, const Simulation& s) {
	if (s.state().warp.texture) return { read(device, s.state().velocity).values, {}, read(device, s.state().warp).values };	 // 「流体化」
	if (!s.state().heat.texture) return { read(device, s.state().velocity).values, read(device, s.state().tint).values, read(device, s.state().smoke).values };	 // 「絵を出し続ける」
	return { read(device, s.state().velocity).values, read(device, s.state().heat).values, read(device, s.state().smoke).values };
}

inline double rms(const std::vector<double>& v) {
	double sum = 0.0;
	for (const double x : v) sum += x * x;
	return std::sqrt(sum / static_cast<double>(v.size()));
}

// 絵。color は、画素の真ん中の位置（0〜1）から、乗算済みアルファの色を返す
inline ComPtr<ID3D11Texture2D> paint(Device& device, UINT width, UINT height, const std::function<std::array<float, 4>(double, double)>& color) {
	const auto t = create_image(device.device(), width, height, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
	std::vector<uint16_t> pixels;
	for (UINT y = 0; y < height; y++)
		for (UINT x = 0; x < width; x++)
			for (const float v : color((x + 0.5) / width, (y + 0.5) / height)) pixels.push_back(float_to_half(v));
	device.context()->UpdateSubresource(t.Get(), 0, nullptr, pixels.data(), width * 8, 0);
	return t;
}

// どの順番で計算しても同じになるか（gpu_tests.cpp）
void check_order(ID3D11Device* d3d, const Record& params);
void check_order(Device& device, const Record& params, Pictures* pictures);

// gpu_look_tests.cpp
void test_look_light(ID3D11Device* d3d);
void test_look_color(ID3D11Device* d3d);
void test_look_glow(ID3D11Device* d3d);
void test_look_ink(ID3D11Device* d3d);
void test_look_extreme(ID3D11Device* d3d);

// gpu_motion_tests.cpp
void test_motion_wind(ID3D11Device* d3d);
void test_motion_edge(ID3D11Device* d3d);
void test_motion_fields(ID3D11Device* d3d);
void test_motion_lift(ID3D11Device* d3d);
void test_motion_decay(ID3D11Device* d3d);
void test_motion_eddies(ID3D11Device* d3d);
void test_motion_speed(ID3D11Device* d3d);
void test_motion_order(ID3D11Device* d3d);
void test_motion_order_solid(ID3D11Device* d3d);
void test_motion_extreme(ID3D11Device* d3d);
void test_motion_long(ID3D11Device* d3d);
void test_motion_tunnel(ID3D11Device* d3d);
void test_fine(ID3D11Device* d3d);
void test_fine_order(ID3D11Device* d3d);
void test_fine_extreme(ID3D11Device* d3d);

// gpu_sheet_tests.cpp
void test_sheet_keep(ID3D11Device* d3d);
void test_sheet_bleed(ID3D11Device* d3d);
void test_sheet_melt(ID3D11Device* d3d);
void test_sheet_move(ID3D11Device* d3d);
void test_sheet_order(ID3D11Device* d3d);
void test_sheet_order_solid(ID3D11Device* d3d);
void test_sheet_extreme(ID3D11Device* d3d);
void test_sheet_long(ID3D11Device* d3d);
void test_sheet_long_full(ID3D11Device* d3d);
void test_sheet_emit(ID3D11Device* d3d);
void test_sheet_emit_order(ID3D11Device* d3d);

// gpu_solid_tests.cpp
void test_solid_pressure(ID3D11Device* d3d);
void test_solid_flow(ID3D11Device* d3d);
void test_solid_move(ID3D11Device* d3d);
void test_solid_layer(ID3D11Device* d3d);
void test_solid_order(ID3D11Device* d3d);
void test_solid_extreme(ID3D11Device* d3d);

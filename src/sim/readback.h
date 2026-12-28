// GPUの画像をメモリに読む（GPUを待つので、テストと書き出しの道具で使う）
#pragma once
#include <vector>

#include "sim/device.h"

namespace f2d::sim {

struct Pixels {
	UINT width = 0, height = 0, channels = 0;
	std::vector<float> values;	// 左上から横へ。1画素に channels 個

	float at(UINT x, UINT y, UINT channel = 0) const { return values[(static_cast<size_t>(y) * width + x) * channels + channel]; }
};
// 32bit と16bit の小数だけ（1・2・4個組）
bool read_texture(Device& device, ID3D11Texture2D* texture, Pixels& out, std::wstring& error);

} // namespace f2d::sim

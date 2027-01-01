#include "sim/shape.h"

#include <algorithm>
#include <cmath>

#include "shaders/shape_cs.h"

namespace f2d::sim {

namespace {

constexpr double kMargin = 16.0;   // 絵のまわりの余白（px）。縁のすぐ外の距離と向きを、画像から読めるようにする
constexpr double kFarthest = 64.0;	// これより遠い所は、この距離とみなす（px）

} // namespace

bool Shape::make(Device& device, uint64_t id, const Pictures::Picture& p, double scale_x, double scale_y, double texel, std::wstring& error) {
	const std::array<double, 3> asked = { scale_x, scale_y, texel };
	if (generation_ == device.generation() && id_ == id && made_ == asked) return true;
	if (generation_ != device.generation()) {
		*this = {};
		if (!device.create_compute(g_shape_cs, sizeof(g_shape_cs), shader_, error)) return false;
		generation_ = device.generation();
	}
	made_.reset();
	size_ = {};
	const double width = p.width * std::abs(scale_x), height = p.height * std::abs(scale_y);
	if (width > 0.01 && height > 0.01) {
		struct {  // shape_cs.hlsl の Shape と同じ並び
			int32_t count[2];
			float pixel[2];
			int32_t stage, jump;
			float farthest;
			int32_t unused;
		} c{};
		static_assert(sizeof(c) == 32);
		const auto axis = [&](double size, UINT from, int n) {
			const UINT count = std::clamp(static_cast<UINT>(std::ceil((size + kMargin * 2.0) / texel - 1e-6)), 2u, 4096u);
			const double pixel = (size + kMargin * 2.0) / count, k = from / size;  // 書く1画素の px と、1px が読む何画素か
			c.count[n] = static_cast<int32_t>(count);
			c.pixel[n] = static_cast<float>(pixel);
			return Resampler::Axis{ count, static_cast<float>((pixel * 0.5 - kMargin) * k), static_cast<float>(pixel * k), 0.0f };
		};
		const Resampler::Axis x = axis(width, p.texture.width, 0), y = axis(height, p.texture.height, 1);
		Device::Texture image, edges[2];
		if (!resampler_.run(device, p.texture.srv.Get(), p.texture.height, std::nullopt, x, y, DXGI_FORMAT_R16_FLOAT, image, error)) return false;
		for (auto& e : edges)
			if (!device.create_texture(x.count, y.count, DXGI_FORMAT_R32G32_FLOAT, e, error)) return false;
		if ((distance_.width != x.count || distance_.height != y.count) && !device.create_texture(x.count, y.count, DXGI_FORMAT_R16_FLOAT, distance_, error)) return false;
		c.farthest = static_cast<float>(kFarthest);
		const auto pass = [&](int stage, int jump, const Device::Texture& from, const Device::Texture& to) {
			c.stage = stage;
			c.jump = jump;
			ComPtr<ID3D11Buffer> constants;
			if (!device.create_constants(&c, sizeof(c), constants, error)) return false;
			run(device, { shader_.Get(), { constants.Get() }, { image.srv.Get(), from.srv.Get() }, to.uav.Get(), groups_of(x.count), groups_of(y.count) });
			return true;
		};
		int now = 0, jump = 1;
		while (jump * std::min(c.pixel[0], c.pixel[1]) < c.farthest) jump *= 2;
		if (!pass(0, 0, {}, edges[now])) return false;
		for (; jump > 0; jump /= 2, now = 1 - now)
			if (!pass(1, jump, edges[now], edges[1 - now])) return false;
		if (!pass(2, 0, edges[now], distance_)) return false;
		size_ = { static_cast<float>(width * 0.5 + kMargin), static_cast<float>(height * 0.5 + kMargin), c.count[0], c.count[1] };
	}
	id_ = id;
	made_ = asked;
	return true;
}

} // namespace f2d::sim

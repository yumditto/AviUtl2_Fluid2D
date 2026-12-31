// 障害物にする絵から、縁までの距離の画像を作る（docs/01_構成案.md の4章）
#pragma once
#include <optional>

#include "core/obstacles.h"
#include "sim/device.h"
#include "sim/pictures.h"

namespace f2d::sim {

class Shape {
public:
	// 絵の番号と拡大率が同じなら作り直さない。texel は、画面の何px を1画素にするか
	bool make(Device& device, uint64_t id, const Pictures::Picture& picture, double scale_x, double scale_y, double texel, std::wstring& error);
	ID3D11ShaderResourceView* view() const { return distance_.srv.Get(); }
	const ShapeSize& size() const { return size_; }

private:
	std::optional<std::array<double, 3>> made_;	 // 今の distance_ を作った値
	uint64_t id_ = 0;
	int generation_ = 0;
	ComPtr<ID3D11ComputeShader> shader_;
	Resampler resampler_;
	Device::Texture distance_;
	ShapeSize size_;
};

} // namespace f2d::sim

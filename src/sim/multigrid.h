// 圧力をマルチグリッドで解く
#pragma once
#include <vector>

#include "core/grid.h"
#include "sim/device.h"

namespace f2d::sim {

class Multigrid {
public:
	static constexpr int kCycles = 2;  // Vサイクルの回数（残り1%以下。tests/gpu_tests.cpp で確かめる）

	bool prepare(Device& device, const Grid& grid, std::wstring& error);
	// 右辺（流れの出入りの差）を書く所。書いてから solve を呼ぶ
	const Device::Texture& right() const { return levels_.front().right; }
	// 0から始めて解く。前の答えは使わない（使うと、前のフレームの圧力も控えに要るため）
	void solve(Device& device, int cycles = kCycles);
	const Device::Texture& pressure() const { return levels_.front().pressure; }

private:
	struct Level {
		Device::Texture pressure, right;
		ComPtr<ID3D11Buffer> constants[2];	// 市松模様の色ごと
	};
	void smooth(Device& device, const Level& level) const;

	std::vector<Level> levels_;	 // 細かい方から
	ComPtr<ID3D11ComputeShader> smooth_, restrict_, prolong_, coarse_;
};

} // namespace f2d::sim

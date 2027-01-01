// 圧力をマルチグリッドで解く
#pragma once
#include <vector>

#include "core/grid.h"
#include "sim/device.h"

namespace f2d::sim {

class Multigrid {
public:
	// Vサイクルの回数（残り1%以下。tests/gpu_tests.cpp で確かめる）。障害物があると、縁の近くが決まるのに回数が要る
	static constexpr int kCycles = 2, kSolidCycles = 3;

	bool prepare(Device& device, const Grid& grid, std::wstring& error);
	// 右辺（流れの出入りの差）を書く所。書いてから solve を呼ぶ
	const Device::Texture& right() const { return levels_.front().right; }
	// 障害物があるとき（grid.solid）：升目の辺の開いている割合を書く所。変えたら spread_open を呼ぶ
	const Device::Texture& open() const { return levels_.front().open; }
	void spread_open(Device& device);
	// 0から始めて解く。前の答えは使わない（使うと、前のフレームの圧力も控えに要るため）
	void solve(Device& device) { solve(device, solid_ ? kSolidCycles : kCycles); }
	void solve(Device& device, int cycles);
	const Device::Texture& pressure() const { return levels_.front().pressure; }

private:
	struct Level {
		UINT nx = 0, ny = 0;	// 升目の数
		Device::Texture pressure, right;
		Device::Texture smoothed;				// 粗い段へ移る前に、なめらかにした圧力。pressure とかわるがわる書く（いちばん粗い段のほか）
		// 障害物があるときだけ（中身は shaders/multigrid.hlsli）
		Device::Texture open;					// いちばん細かい段：辺の開いている割合
		Device::Texture across, down;			// 粗い段：左と上の辺の通りやすさ
		Device::Texture groups, parts;			// いちばん粗い段のほか：つながった組の番号と、1つ粗い段の、どちらの圧力に入るか
		ComPtr<ID3D11Buffer> constants;
	};
	// 段の大きさや障害物のあるなしで、使い分けるシェーダーの組
	struct Shaders {
		ComPtr<ID3D11ComputeShader> smooth, restrict, prolong, coarse, group, part, link;
	};
	const Shaders& shaders_for(const Level& fine) const { return solid_ && &fine != &levels_.front() ? split_ : first_; }
	static void set_openness(Dispatch& dispatch, const Level& level);
	// from を、全部の升目を2回直して to に書く。from がなければ、0から始める
	void smooth(Device& device, const Level& level, const Device::Texture* from, const Device::Texture& to) const;

	std::vector<Level> levels_;	 // 細かい方から
	bool solid_ = false;
	Shaders first_, split_;	 // いちばん細かい段の物と、障害物があるときの粗い段の物
};

} // namespace f2d::sim

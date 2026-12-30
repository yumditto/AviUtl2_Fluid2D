// 状態から絵を作る。流れは計算し直さない
#pragma once
#include "sim/device.h"
#include "sim/solver.h"

namespace f2d::sim {

enum class View { Velocity = 0, Pressure = 1, Heat = 2, Source = 3, Obstacle = 4, Result = 5 };	 // 4まで：view_cs.hlsl の kind

class Look {
public:
	// target（画面と同じ大きさ）に、煙の絵か確認表示を描く。StateScope の中で呼ぶ
	bool draw(Device& device, Solver& solver, const FluidState& state, View view, const LookParams& params, ID3D11Texture2D* target, std::wstring& error);

private:
	struct Shaders {
		ComPtr<ID3D11ComputeShader> view, smoke;
	};
	Shaders shaders_[2];  // 障害物がないときと、あるとき
	Device::Texture own_;  // target に直接書けないときだけ使う
	int generation_ = 0;
};

} // namespace f2d::sim

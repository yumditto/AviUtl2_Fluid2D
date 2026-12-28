// 計算シェーダーで絵を作り、本体の画像へ渡す（S0：単色だけ）
#pragma once
#include "sim/device.h"

namespace f2d::sim {

enum class Handover { Direct, Copy };  // 本体の画像へ直接書く／自前の画像に書いて写す

class Painter {
public:
	// target の全面を color（乗算済みアルファ）で塗る。StateScope の中で呼ぶ
	bool fill(Device& device, ID3D11Texture2D* target, const float color[4], Handover how, std::wstring& error);
	// target に計算シェーダーで直接書けるか（UAV を作れる設定か）
	static bool can_write(ID3D11Texture2D* target);

private:
	ComPtr<ID3D11ComputeShader> shader_;
	Device::Texture own_;
	int generation_ = 0;
};

// 自前のテクスチャに1ずつ足していく（次のフレームまで残るかを見る。docs/05 #1）
class Counter {
public:
	// 1を足して、GPUから読んだ値を返す。StateScope の中で呼ぶ
	bool step(Device& device, float& value, std::wstring& error);
	int expected() const { return expected_; }

private:
	ComPtr<ID3D11ComputeShader> shader_;
	Device::Texture value_;
	int generation_ = 0;
	int expected_ = 0;
};

// 1画素を読む（GPUを待つので、確かめるときだけ使う）。対応：R32_FLOAT、R16G16B16A16_FLOAT、R8G8B8A8_UNORM
bool read_pixel(Device& device, ID3D11Texture2D* texture, UINT x, UINT y, float out[4], std::wstring& error);

} // namespace f2d::sim

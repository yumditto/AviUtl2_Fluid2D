// 絵を描く間だけ使う入れ物。同じ大きさの絵を描く物どうしで分け合う
#pragma once
#include <memory>
#include <string>
#include <vector>

#include "sim/device.h"

namespace f2d::sim {

// 1段ごとに半分の大きさになる絵の組。1つの画像に、段として入れる
struct Chain {
	struct Level {
		UINT width = 0, height = 0;
		ComPtr<ID3D11ShaderResourceView> srv;
		ComPtr<ID3D11UnorderedAccessView> uav;
	};
	ComPtr<ID3D11Texture2D> texture;
	ComPtr<ID3D11ShaderResourceView> srv;  // 全部の段
	std::vector<Level> levels;
	DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;

	// いちばん細かい段が width×height の物にする。もうそうなら、何もしない。段は most までか、1画素になるまで
	bool prepare(Device& device, UINT width, UINT height, DXGI_FORMAT wanted, size_t most, std::wstring& error);
};

// 絵を縮める
class Shrinker {
public:
	// 段 first より後ろを、1つ前の段を半分に縮めて作る。first が0なら、いちばん細かい段も from（width×height）から作る
	bool fill(Device& device, Chain& chain, size_t first, std::wstring& error, ID3D11ShaderResourceView* from = nullptr, UINT width = 0, UINT height = 0);

private:
	ComPtr<ID3D11ComputeShader> shader_;
};

struct Canvas {
	// このデバイスで、width×height の絵を描くための物。まだなければ作る
	static std::shared_ptr<Canvas> share(Device& device, UINT width, UINT height);

	Chain smoke, tint;		// 半分ずつ縮めた、煙の量と色
	Device::Texture light;	// light_cs の結果
	Device::Texture drawn;	// 光のにじみを重ねる前の絵
	Chain bright, glow;		// 光のにじみ

private:
	int generation_ = 0;
	UINT width_ = 0, height_ = 0;
};

} // namespace f2d::sim

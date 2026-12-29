// GPUの仕事を溜めすぎないようにし、かかった時間を測る
#pragma once
#include <array>
#include <deque>

#include "sim/device.h"

namespace f2d::sim {

// 1フレーム分ずつ命令を送り、GPUが遅れていたら待つ（長い計算をまとめて送ると、Windowsに止められるため）
class Pacer {
public:
	void submit(Device& device);

private:
	static constexpr size_t kAhead = 3;	 // 先に送ってよい数
	std::deque<ComPtr<ID3D11Query>> waiting_;
};

// GPUの時間を測る。結果は何フレームかあとに、待たずに受け取る
class GpuClock {
public:
	void begin(Device& device);
	void end(Device& device);
	// 終わった測定が1つあれば、ミリ秒を入れて true
	bool take(Device& device, double& ms);

private:
	struct Span {
		ComPtr<ID3D11Query> disjoint, start, stop;
		bool busy = false;
	};
	std::array<Span, 8> spans_;
	size_t next_ = 0, oldest_ = 0;
	bool open_ = false;
};

} // namespace f2d::sim

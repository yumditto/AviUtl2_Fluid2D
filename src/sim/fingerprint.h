// 同じフレームを計算し直したとき、前と1ビットも違わないかを、動かしながら確かめる
// 状態の全部の値を、GPUで64bitの短い値にして比べる。結果は何フレームかあとに受け取る
#pragma once
#include <cstdint>
#include <deque>
#include <map>
#include <vector>

#include "sim/device.h"
#include "sim/solver.h"

namespace f2d::sim {

class Fingerprint {
public:
	// 計算した状態を渡す。StateScope の中で呼ぶ。作れない物があったときは、確かめないだけで続ける
	void add(Device& device, int frame, const FluidState& state);
	// 届いた結果を、前に同じフレームを計算したときと比べる。wait なら、全部届くまで待つ
	void collect(Device& device, bool wait = false);
	// 設定が変わったので、frame から後ろの結果を忘れる
	void drop_from(int frame);

	struct Report {
		long long compared = 0;	  // 計算し直して比べた数
		long long different = 0;  // そのうち、違った数
		int first = 0;			  // 初めて違ったフレーム
	};
	const Report& report() const { return report_; }

private:
	struct Waiting {
		int frame;
		ComPtr<ID3D11Buffer> buffer;  // メインメモリ
	};
	bool prepare(Device& device);

	static constexpr size_t kWaiting = 16;	// 受け取りを待つ数の上限
	ComPtr<ID3D11ComputeShader> shader_;
	ComPtr<ID3D11Buffer> sum_;
	ComPtr<ID3D11UnorderedAccessView> sum_view_;
	std::deque<Waiting> waiting_;
	std::vector<ComPtr<ID3D11Buffer>> spare_;
	std::map<int, uint64_t> seen_;	// フレーム → 前の結果
	Report report_;
	int generation_ = 0;
};

} // namespace f2d::sim

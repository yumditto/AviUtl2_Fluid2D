// 複数の流体で、VRAMやメモリの全体の量を分け合う
#pragma once
#include <cstddef>
#include <vector>

namespace f2d {

// ほかの流体が使っている量
struct Holder {
	double used = 0.0;	// バイト
	long long last = 0;	 // 最後に描かれた回（大きいほど新しい）
	bool active = false;  // 今も描かれているか
};

struct Share {
	double limit = 0.0;			// 自分が使ってよい量
	std::vector<size_t> empty;	// 先に空にする物（others の番号）
};
// allowed：全体で使ってよい量。asked：自分の設定の上限
// 今描かれている物どうしは同じ量ずつ分け、足りなければ、描かれていない物を古い順に空にする
Share share_out(double allowed, double asked, const std::vector<Holder>& others);

// 全体で使ってよい量。空きが少し動くたびに上限が揺れて、控えを捨てすぎないようにする
class SteadyLimit {
public:
	// free_with_ours：今の空き ＋ 自分たちが使っている量。その半分までを使う
	double update(double free_with_ours);

private:
	double limit_ = 0.0;
};

} // namespace f2d

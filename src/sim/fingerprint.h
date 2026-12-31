// 同じフレームを計算し直したとき、前と1ビットも違わないかを、動かしながら確かめる
// 状態の全部の値を、GPUで短い値にして比べる。結果は何フレームかあとに受け取る
// 違ったときに原因を探せるように、画面を8×8に分けた場所ごとに、計算に使った物の値も一緒に残す
// 状態は2回読む。計算のすぐあとに読んだ値は、書き終わる前の物のことがある疑いがあるため（docs/05 #32）。比べるのは2回目の値
#pragma once
#include <array>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <utility>
#include <vector>

#include "sim/device.h"
#include "sim/solver.h"

namespace f2d::sim {

class Fingerprint {
public:
	// 計算した状態を渡す。solver は、計算したあとの物（使った絵と値も見る）。StateScope の中で呼ぶ。作れない物があったときは、確かめないだけで続ける
	void add(Device& device, int frame, const FluidState& state, const Solver* solver = nullptr);
	// 届いた結果を、前に同じフレームを計算したときと比べる。wait なら、全部届くまで待つ
	void collect(Device& device, bool wait = false);
	// 設定が変わったので、frame から後ろの結果を忘れる
	void drop_from(int frame);

	struct Report {
		long long compared = 0;	  // 計算し直して比べた数
		long long different = 0;  // そのうち、違った数
		int first = 0;			  // 初めて違ったフレーム
		long long misread = 0;	  // 計算した物のうち、1回目と2回目に読んだ値が違った数。状態は1つなので、読み違い
	};
	const Report& report() const { return report_; }

	static constexpr int kAcross = 8;  // 画面を横と縦にいくつに分けるか
	// kOpen から kShapes は、計算に使った物。kAgain からの3つは、2回目に読んだ流速・熱・煙
	enum Part { kVelocity, kHeat, kSmoke, kOpen, kPictures, kShapes, kAgain, kParts = kAgain + kOpen };
	// 前のフレームまでは同じだったのに、違った所。misread なら、1回目と2回目に読んだ値の違い
	struct Difference {
		int frame = 0;
		long long before = 0, now = 0;	   // 何番目に計算した物か
		std::array<int, kAgain> places{};  // 種類ごとの、違った場所の数
		int x = 0, y = 0;				   // 状態の違った場所の、最初の1つ（左上が0）
		bool values = false;			   // 発生源と障害物の値（位置など）も違う
		bool misread = false;
		// 見つけてすぐ、もう一度計算した結果（Simulation が入れる）。今の結果と違った画素の数（計算できなければ -1）と、いちばん違う所の値
		std::optional<int> texels;
		float now_value = 0.0f, again_value = 0.0f;
	};
	std::vector<Difference>& differences() { return differences_; }
	// 前に受け取ったあとの分
	std::vector<Difference> take_differences() { return std::exchange(differences_, {}); }

private:
	struct Values {
		std::array<uint32_t, static_cast<size_t>(kParts) * kAcross * kAcross> gpu{};  // 種類、縦、横の順
		uint64_t things = 0;	 // 発生源と障害物の値
		long long turn = 0;		 // 何番目に計算した物か
	};
	struct Waiting {
		int frame;
		ComPtr<ID3D11Buffer> buffer;  // メインメモリ
		Values values;
	};
	bool prepare(Device& device);
	void sum(Device& device, const ComPtr<ID3D11ComputeShader>& shader, Dispatch pass, Part first);
	void compare(int frame, const Values& values);

	static constexpr size_t kWaiting = 16;	// 受け取りを待つ数の上限
	ComPtr<ID3D11ComputeShader> state_shader_, things_shader_;
	ComPtr<ID3D11Buffer> sum_;
	ComPtr<ID3D11UnorderedAccessView> sum_view_;
	std::deque<Waiting> waiting_;
	std::vector<ComPtr<ID3D11Buffer>> spare_;
	std::map<int, Values> seen_;  // フレーム → 前の結果
	std::set<int> wrong_;		  // 最後に計算したとき、前と違ったフレーム
	std::vector<Difference> differences_;
	Report report_;
	long long turn_ = 0;
	int generation_ = 0;
};

} // namespace f2d::sim

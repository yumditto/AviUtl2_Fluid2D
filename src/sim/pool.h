// 全部の流体を合わせて、VRAM・メモリ・待つ時間を使いすぎないようにする
// 使う側は、全体で1つの鍵を掛けてから呼ぶ（Device と同じ）
#pragma once
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "core/share.h"
#include "sim/simulation.h"

namespace f2d::sim {

class Pool;

// 1組の計算。作ると Pool に入り、消えると外れる
class Fluid {
public:
	explicit Fluid(Pool& pool);
	~Fluid();
	Fluid(const Fluid&) = delete;
	Fluid& operator=(const Fluid&) = delete;

	Simulation simulation;

private:
	friend class Pool;
	Pool& pool_;
	long long drawn_ = 0;  // 最後に描かれた回。0なら、まだ描かれていない
	int target_ = -1;	   // 途中で止めたときの、頼まれたフレーム
	double wait_ = 0.0;	   // この回の、残りの待つ時間（秒）
	bool changed_ = false;  // この回に、設定が変わったか
	std::shared_ptr<const Record> record_;								// 前に頼まれた設定
	std::optional<std::chrono::steady_clock::time_point> changed_at_;	// 設定が最後に変わって、それを計算し終えた時刻
};

class Pool {
public:
	struct Request {
		std::shared_ptr<const Record> record;
		int frame = 0;
		CacheLimits limits;					   // この流体の設定の上限
		double seconds = Simulation::kNoLimit;  // 待つ時間。1回の描画の中の、全部の流体で分け合う
		int64_t drawing = 0;				   // どの描画か
		Pictures* pictures = nullptr;		   // 別のレイヤーの絵
	};
	// fluid を、頼まれたフレームの状態にする。StateScope の中で呼ぶ。時間が足りなければ途中で止まる（simulation.done() が false）
	bool advance(Device& device, Fluid& fluid, const Request& request, std::wstring& error);
	// 絵が足りなくて止まったとき、用意してから同じ頼みの続きを計算する。seconds は、用意にかかった時間
	bool resume(Device& device, Fluid& fluid, const Request& request, double seconds, std::wstring& error);
	// この回に、まだ待てるか
	bool can_wait(const Fluid& fluid) const { return fluid.wait_ > 0.0; }

private:
	friend class Fluid;
	CacheLimits share(Device& device, const Fluid& self, CacheLimits asked);
	bool empty_others(const Fluid& self);
	bool run(Device& device, Fluid& fluid, const Request& request, std::wstring& error);

	static constexpr double kAgain = 0.5;  // 途中の絵を出したあと、続きを計算するときに待つ時間（秒）。帯が動いて見え、操作もできるように短くする
	static constexpr double kDragging = 1.0;	 // この時間（秒）の間に設定がまた変わったら、ドラッグの途中とみなす
	static constexpr double kDragWait = 0.2;  // ドラッグの途中で待つ時間（秒）。つまんだ点が、手に付いて動くように短くする
	static constexpr long long kActive = 8;	 // この回数の中で描かれていれば、今も描かれていると見なす
	std::vector<Fluid*> fluids_;
	SteadyLimit vram_, memory_;
	std::optional<int64_t> drawing_;
	long long round_ = 0;
	double spent_ = 0.0;  // この回に使った時間（秒）
};

} // namespace f2d::sim

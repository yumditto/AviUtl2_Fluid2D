// 1つの流体。設定とフレーム番号を渡すと、そのフレームの状態まで計算する
#pragma once
#include <utility>
#include <vector>

#include "core/params.h"
#include "sim/device.h"
#include "sim/gpu_clock.h"
#include "sim/solver.h"

namespace f2d::sim {

class Simulation {
public:
	// frame（始まりが0）の状態にする。StateScope の中で呼ぶ
	// いちばん近い控えか、今の続きから計算する。設定が変わったときは、始めから計算し直す
	bool advance(Device& device, const SimParams& params, int frame, std::wstring& error);

	const FluidState& state() const { return state_; }
	Solver& solver() { return solver_; }
	// 計算したフレームの数（作ってからの合計）
	long long computed() const { return computed_; }
	// 1フレームの計算にかかったGPUの時間（ミリ秒）。前に受け取ったあとの分だけ
	std::vector<double> take_times() { return std::exchange(times_, {}); }

private:
	// 何フレーム目まで計算した状態かと、その状態。GPUのメモリに置く
	struct Saved {
		int done;
		FluidState state;
	};
	static constexpr int kInterval = 30;  // 控えを残す間隔の始めの値（フレーム）
	static constexpr size_t kSavedBytes = 400'000'000;	// 控えの合計の上限の目安（S2で設定の値にする）

	bool restart(Device& device, const SimParams& params, std::wstring& error);
	void jump(Device& device, int target);  // target 以前で、いちばん後ろの控えに移る。なければ始めに戻る
	void save(Device& device);

	SimParams params_;
	Solver solver_;
	FluidState state_;
	Pacer pacer_;
	GpuClock clock_;
	std::vector<double> times_;
	int generation_ = 0;  // 作ったときのデバイスの世代。0なら、まだ作っていない
	int done_ = 0;		  // 始まる前の分も入れて、計算したフレームの数
	long long computed_ = 0;
	std::vector<Saved> saved_;	// 前から順
	int interval_ = kInterval;	// いっぱいになるたびに、1つおきに捨てて2倍に広げる
};

} // namespace f2d::sim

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
	// 続きなら足りない分だけ進め、設定が変わったときと前に戻るときは、始めから計算し直す（控えはS1の後半とS2で入れる）
	bool advance(Device& device, const SimParams& params, int frame, std::wstring& error);

	const FluidState& state() const { return state_; }
	Solver& solver() { return solver_; }
	// 計算したフレームの数（作ってからの合計）
	long long computed() const { return computed_; }
	// 1フレームの計算にかかったGPUの時間（ミリ秒）。前に受け取ったあとの分だけ
	std::vector<double> take_times() { return std::exchange(times_, {}); }

private:
	bool restart(Device& device, const SimParams& params, std::wstring& error);

	SimParams params_;
	Solver solver_;
	FluidState state_;
	Pacer pacer_;
	GpuClock clock_;
	std::vector<double> times_;
	int generation_ = 0;  // 作ったときのデバイスの世代。0なら、まだ作っていない
	int done_ = 0;		  // 始まる前の分も入れて、計算したフレームの数
	long long computed_ = 0;
};

} // namespace f2d::sim

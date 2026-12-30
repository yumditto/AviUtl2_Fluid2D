// 1つの流体。設定の記録とフレーム番号を渡すと、そのフレームの状態まで計算する
// 状態は「フレーム → 状態」の棚（Checkpoints）で持つので、どの順番で呼ばれても同じ結果になる
#pragma once
#include <memory>
#include <optional>
#include <utility>
#include <vector>

#include "core/checkpoint.h"
#include "core/record.h"
#include "sim/device.h"
#include "sim/fingerprint.h"
#include "sim/gpu_clock.h"
#include "sim/solver.h"

namespace f2d::sim {

// 控えを置く量。変えても絵は変わらない
struct CacheLimits {
	int interval = 0;  // メモリに控える間隔（フレーム）。0は自動
	double vram = 1e9, memory = 4e9;  // バイト

	bool operator==(const CacheLimits&) const = default;
};

class Simulation {
public:
	// frame（始まりが0）の状態にする。StateScope の中で呼ぶ
	// いちばん近い状態から計算する。設定が変わったときは、変わったフレームから後ろだけを捨てる
	bool advance(Device& device, std::shared_ptr<const Record> record, int frame, const CacheLimits& limits, std::wstring& error);
	bool advance(Device& device, const Record& record, int frame, std::wstring& error) { return advance(device, std::make_shared<Record>(record), frame, {}, error); }

	// 最後に advance したフレームの状態
	const FluidState& state() const { return states_.vram().at(frame_); }
	Solver& solver() { return solver_; }
	// 残している状態を全部手放す。次は始めから計算する。本体の命令の列は使わない
	void clear();

	struct Usage {
		size_t vram_count = 0, memory_count = 0;  // 残している状態の数
		size_t state_bytes = 0;					  // 1つの大きさ
	};
	Usage usage() const { return { states_.vram().size(), states_.memory().size(), generation_ ? FluidState::bytes(solver_.grid()) : 0 }; }
	// 計算したフレームの数（作ってからの合計）
	long long computed() const { return computed_; }
	// 計算し直したときに、前と同じ結果だったか
	const Fingerprint& fingerprint() const { return fingerprint_; }
	Fingerprint& fingerprint() { return fingerprint_; }
	// 1フレームの計算にかかったGPUの時間（ミリ秒）。前に受け取ったあとの分だけ
	std::vector<double> take_times() { return std::exchange(times_, {}); }

private:
	bool accept(Device& device, std::shared_ptr<const Record> record, std::wstring& error);
	bool start_from(Device& device, int target, int& frame, std::wstring& error);
	bool take_vram(Device& device, int target, std::optional<int> in_use, FluidState& out, std::wstring& error);
	void keep_in_memory(Device& device, int frame);

	std::shared_ptr<const Record> record_;
	Solver solver_;
	Checkpoints<FluidState> states_;
	Fingerprint fingerprint_;
	Pacer pacer_;
	GpuClock clock_;
	std::vector<double> times_;
	int generation_ = 0;  // 作ったときのデバイスの世代。0なら、まだ作っていない
	int frame_ = 0;		  // 最後に advance したフレーム
	long long computed_ = 0;
};

} // namespace f2d::sim

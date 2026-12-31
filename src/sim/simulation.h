// 1つの流体。設定の記録とフレーム番号を渡すと、そのフレームの状態まで計算する
// 状態は「フレーム → 状態」の棚（Checkpoints）で持つので、どの順番で呼ばれても同じ結果になる
#pragma once
#include <limits>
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
	static constexpr double kNoLimit = std::numeric_limits<double>::infinity();

	// frame（始まりが0）の状態にする。StateScope の中で呼ぶ
	// いちばん近い状態から計算する。設定が変わったときは、変わったフレームから後ろだけを捨てる
	// seconds：この秒数を過ぎたら、途中のフレームで止める（1フレームは必ず進む）。同じ frame でまた呼ぶと、続きから進む
	// pictures：別のレイヤーの絵。まだない絵が要るフレームの手前で止まる（lacks() がその番号）。用意して、また呼ぶと続きから進む
	bool advance(Device& device, std::shared_ptr<const Record> record, int frame, const CacheLimits& limits, std::wstring& error, double seconds = kNoLimit, Pictures* pictures = nullptr);
	bool advance(Device& device, const Record& record, int frame, std::wstring& error) { return advance(device, std::make_shared<Record>(record), frame, {}, error); }

	// 頼まれたフレームまで計算できたか
	bool done() const { return frame_ == target_; }
	// 絵がなくて止まったときの、その絵が要るフレーム（始まる前なら、マイナスもある）
	std::optional<int> lacks() const { return lacks_; }
	// 始まる前も入れた、計算するフレームの数と、済んだ数
	struct Progress {
		int done = 0, total = 0;
	};
	Progress progress() const { return { frame_ + preroll_, target_ + preroll_ }; }
	// 最後に advance して着いたフレームの状態
	const FluidState& state() const { return states_.vram().at(frame_); }
	// ほかの流体と分け合うので、advance のすぐあとに使う（その間に別の流体を advance すると、値が変わる）
	Solver& solver() { return *solver_; }
	const Checkpoints<FluidState>& cached() const { return states_; }
	// 残している状態を手放す。次は始めから（VRAMだけなら、メモリの控えから）計算する。本体の命令の列は使わない
	// 計算の結果の短い値（fingerprint）は残す。設定が同じなら、次に計算し直したときも同じ結果になるはずなので
	void clear() { states_.clear(); }
	void clear_vram() { states_.clear_vram(); }
	void clear_memory() { states_.clear_memory(); }
	// 1つの状態の大きさ（バイト）
	double state_bytes() const { return solver_ ? static_cast<double>(FluidState::bytes(solver_->grid())) : 0.0; }
	// 使っている量（使い回す入れ物も入れる）
	double vram_bytes() const { return state_bytes() * static_cast<double>(states_.vram_total()); }
	double memory_bytes() const { return state_bytes() * static_cast<double>(states_.memory_total()); }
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
	void examine(Device& device, Fingerprint::Difference& d, Pictures* pictures);

	std::shared_ptr<const Record> record_;
	std::shared_ptr<Solver> solver_;
	Checkpoints<FluidState> states_;
	Fingerprint fingerprint_;
	Pacer pacer_;
	GpuClock clock_;
	std::vector<double> times_;
	int generation_ = 0;  // 作ったときのデバイスの世代。0なら、まだ作っていない
	int preroll_ = 0;	  // 始まる前に計算するフレームの数
	int frame_ = 0, target_ = 0;  // 最後に advance で着いたフレームと、頼まれたフレーム
	std::optional<int> lacks_;
	long long computed_ = 0;
	int examined_ = 0;
};

} // namespace f2d::sim

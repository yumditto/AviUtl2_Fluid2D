#include "sim/simulation.h"

#include <algorithm>
#include <chrono>
#include <utility>

namespace f2d::sim {

namespace {

// bytes の中に、大きさ size の物がいくつ置けるか
size_t count_in(double bytes, size_t size) { return static_cast<size_t>(std::max(bytes, 0.0) / static_cast<double>(size)); }

constexpr int kFirst = std::numeric_limits<int>::min();	 // 始まる前も入れた、全部のフレーム

// このフレームで使う発生源か障害物の絵が、まだ用意できていないか
bool missing(const SimSetup& setup, const FrameParams& p, int frame, const Pictures* pictures) {
	if (!pictures) return false;
	return std::any_of(p.sources.begin(), p.sources.end(), [&](const SourceParams& s) { return s.kind == SourceKind::Layer && s.body && !pictures->has(s.picture) && emits(setup, s, frame); }) ||
		   std::any_of(p.obstacles.begin(), p.obstacles.end(), [&](const ObstacleParams& o) { return o.kind == ObstacleKind::Layer && o.body && !pictures->has(o.picture); });
}

} // namespace

// 設定の記録を受け取り、変わったフレームから後ろの状態を捨てる
bool Simulation::accept(Device& device, std::shared_ptr<const Record> record, std::wstring& error) {
	const Grid grid = make_grid(record->setup);
	if (generation_ != device.generation() || grid != solver_->grid()) {
		generation_ = 0;  // 途中で失敗したら、次も作り直す
		states_.clear();
		fingerprint_.drop_from(kFirst);
		pacer_ = {};
		clock_ = {};
		solver_.reset();
		solver_ = Solver::share(device, grid, error);
		if (!solver_) return false;
		generation_ = device.generation();
	} else if (record != record_) {
		const int change = first_change(*record_, *record);
		if (change != kNoChange) {
			// 始まりから違えば、始まる前の計算も違う
			const int from = change > 0 ? change : kFirst;
			states_.drop_from(from);
			fingerprint_.drop_from(from);
		}
	}
	record_ = std::move(record);
	preroll_ = make_stepping(record_->setup).preroll;
	return true;
}

bool Simulation::take_vram(Device& device, int target, std::optional<int> in_use, FluidState& out, std::wstring& error) {
	for (;;) {
		out = states_.take_vram(target, in_use);
		if (out || out.create(device, solver_->grid(), error)) return true;
		out = {};
		if (!states_.shrink_vram()) return false;  // 上限まで置けないときは、今ある分だけで続ける
	}
}

// target 以前で、いちばん後ろの状態をVRAMに用意する。なければ、何もない状態から始める
bool Simulation::start_from(Device& device, int target, int& frame, std::wstring& error) {
	const auto nearest = states_.nearest(target);
	frame = nearest.value_or(-preroll_);
	if (states_.vram().count(frame)) return true;
	FluidState state;
	if (!take_vram(device, target, std::nullopt, state, error)) return false;
	if (nearest) state.copy_from(device, states_.memory().at(frame));
	else state.clear(device);
	states_.put_vram(frame, std::move(state));
	return true;
}

void Simulation::keep_in_memory(Device& device, int frame) {
	if (!states_.wants_memory(frame)) return;
	FluidState state = states_.take_memory();
	std::wstring error;	 // 作れなければ、今ある分だけで続ける
	if (!state && !state.create(device, solver_->grid(), error, Device::Place::Memory)) {
		states_.shrink_memory();
		return;
	}
	state.copy_from(device, states_.vram().at(frame));
	states_.put_memory(frame, std::move(state));
}

bool Simulation::advance(Device& device, std::shared_ptr<const Record> record, int frame, const CacheLimits& limits, std::wstring& error, double seconds, Pictures* pictures) {
	const auto begin = std::chrono::steady_clock::now();
	const auto late = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count() >= seconds; };
	if (!accept(device, std::move(record), error)) return false;
	const size_t size = FluidState::bytes(solver_->grid());
	const int target = std::max(frame, 0);
	states_.set_limits(limits.interval, count_in(limits.vram, size), count_in(limits.memory, size), target);
	lacks_.reset();
	int at = 0;
	if (!start_from(device, target, at, error)) return false;
	for (const int from = at; at < target && (at == from || !late());) {
		if (missing(record_->setup, record_->at(at + 1), at + 1, pictures)) {
			lacks_ = at + 1;
			break;
		}
		FluidState next;
		if (!take_vram(device, target, at, next, error) || !solver_->use(device, record_->setup, record_->at(at + 1), at + 1, pictures, error)) return false;
		clock_.begin(device);
		solver_->step_frame(device, states_.vram().at(at), next);
		clock_.end(device);
		fingerprint_.add(device, at + 1, next, solver_.get());	 // 流れの計算ではないので、時間に入れない
		states_.put_vram(++at, std::move(next));
		keep_in_memory(device, at);
		pacer_.submit(device);
		computed_++;
		fingerprint_.collect(device);
		for (double ms = 0.0; clock_.take(device, ms);) times_.push_back(ms);
	}
	frame_ = at;
	target_ = target;
	return solver_->use(device, record_->setup, record_->at(at), at, pictures, error);	 // 確認表示の圧力も、このフレームの値で計算する
}

} // namespace f2d::sim

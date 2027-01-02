#include "sim/simulation.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <utility>

#include "sim/readback.h"

namespace f2d::sim {

namespace {

// bytes の中に、大きさ size の物がいくつ置けるか
size_t count_in(double bytes, size_t size) { return static_cast<size_t>(std::max(bytes, 0.0) / static_cast<double>(size)); }

constexpr int kFirst = std::numeric_limits<int>::min();	 // 始まる前も入れた、全部のフレーム

// このフレームで使う発生源か障害物の絵が、まだ用意できていないか
bool missing(const SimSetup& setup, const FrameParams& p, int frame, const Pictures* pictures) {
	if (!pictures) return false;
	if (setup.map && p.sheet.picture && !pictures->has(p.sheet.picture)) return true;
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
	else state.clear(device, wind_of(record_->at(frame)));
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

// 結果が前と違ったフレームを、1つ前の状態からもう一度計算して、画素ごとに比べる。GPUを待つので、少しの回数だけ
void Simulation::examine(Device& device, Fingerprint::Difference& d, Pictures* pictures) {
	constexpr int kMost = 8;
	const auto now = states_.vram().find(d.frame), from = states_.vram().find(d.frame - 1);
	if (d.texels) return;
	d.texels = -1;
	if (now == states_.vram().end() || from == states_.vram().end() || examined_++ >= kMost) return;
	FluidState again;
	std::wstring error;	 // 調べられないだけなので、続ける
	if (!again.create(device, solver_->grid(), error) || !solver_->use(device, record_->setup, record_->at(d.frame), d.frame, pictures, error)) return;
	solver_->step_frame(device, from->second, again);
	int texels = 0;
	for (const auto part : { &FluidState::smoke, &FluidState::tint, &FluidState::warp, &FluidState::heat, &FluidState::velocity }) {
		const Device::Texture &a = now->second.*part, &b = again.*part;
		Pixels one, two;
		if (!a.texture) continue;
		if (!read_texture(device, a.texture.Get(), one, error) || !read_texture(device, b.texture.Get(), two, error)) return;
		const bool first = texels == 0;
		float most = -1.0f;
		for (size_t i = 0; i < one.values.size(); i += one.channels) {
			bool same = true;
			for (size_t c = i; c < i + one.channels; c++) {
				if (one.values[c] == two.values[c]) continue;
				same = false;
				if (const float away = std::abs(one.values[c] - two.values[c]); first && away > most) {
					most = away;
					d.now_value = one.values[c];
					d.again_value = two.values[c];
				}
			}
			if (!same) texels++;
		}
	}
	d.texels = texels;
}

bool Simulation::advance(Device& device, std::shared_ptr<const Record> record, int frame, const CacheLimits& limits, std::wstring& error, double seconds, Pictures* pictures) {
	const auto begin = std::chrono::steady_clock::now();
	const auto late = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count() >= seconds; };
	if (!accept(device, std::move(record), error)) return false;
	const size_t size = FluidState::bytes(solver_->grid());
	const int target = std::max(frame, std::max(-preroll_, 0));	 // 「流体化」では、絵が動き始めるフレームより前は計算しない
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
		for (auto& d : fingerprint_.differences()) examine(device, d, pictures);
		for (double ms = 0.0; clock_.take(device, ms);) times_.push_back(ms);
	}
	frame_ = at;
	target_ = target;
	return solver_->use(device, record_->setup, record_->at(at), at, pictures, error);	 // 確認表示の圧力も、このフレームの値で計算する
}

} // namespace f2d::sim

#include "sim/simulation.h"

#include <algorithm>
#include <utility>

namespace f2d::sim {

bool Simulation::restart(Device& device, const SimParams& params, std::wstring& error) {
	saved_.clear();
	interval_ = kInterval;
	const Grid grid = make_grid(params.width, params.height, params.cell, params.texel);
	if (generation_ != device.generation() || grid != solver_.grid()) {
		generation_ = 0;  // 途中で失敗したら、次も作り直す
		pacer_ = {};
		clock_ = {};
		if (!solver_.prepare(device, grid, error) || !state_.create(device, grid, error)) return false;
	}
	if (!solver_.set_params(device, params, error)) {
		generation_ = 0;
		return false;
	}
	state_.clear(device);
	params_ = params;
	done_ = 0;
	generation_ = device.generation();
	return true;
}

void Simulation::jump(Device& device, int target) {
	const auto after = std::find_if(saved_.begin(), saved_.end(), [=](const Saved& s) { return s.done > target; });
	if (after == saved_.begin()) {
		state_.clear(device);
		done_ = 0;
		return;
	}
	const Saved& nearest = *(after - 1);
	state_.copy_from(device, nearest.state);
	done_ = nearest.done;
}

void Simulation::save(Device& device) {
	if (done_ % interval_ != 0 || (!saved_.empty() && saved_.back().done >= done_)) return;
	if (saved_.size() >= std::max<size_t>(kSavedBytes / FluidState::bytes(solver_.grid()), 2)) {
		interval_ *= 2;
		std::erase_if(saved_, [this](const Saved& s) { return s.done % interval_ != 0; });
		if (done_ % interval_ != 0) return;
	}
	Saved s{ done_, {} };
	std::wstring error;	 // 作れなければ残さないだけ。計算は続けられる
	if (!s.state.create(device, solver_.grid(), error)) return;
	s.state.copy_from(device, state_);
	saved_.push_back(std::move(s));
}

bool Simulation::advance(Device& device, const SimParams& params, int frame, std::wstring& error) {
	const bool same = generation_ == device.generation() && params == params_;
	const int target = std::max(frame, 0) + make_stepping(params).preroll;
	if (!same && !restart(device, params, error)) return false;
	const bool ahead = std::any_of(saved_.begin(), saved_.end(), [&](const Saved& s) { return s.done > done_ && s.done <= target; });
	if (target < done_ || ahead) jump(device, target);
	while (done_ < target) {
		clock_.begin(device);
		solver_.step_frame(device, state_);
		clock_.end(device);
		pacer_.submit(device);
		done_++;
		computed_++;
		save(device);
		for (double ms = 0.0; clock_.take(device, ms);) times_.push_back(ms);
	}
	return true;
}

} // namespace f2d::sim

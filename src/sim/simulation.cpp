#include "sim/simulation.h"

#include <algorithm>

namespace f2d::sim {

bool Simulation::restart(Device& device, const SimParams& params, std::wstring& error) {
	const Grid grid = make_grid(params.width, params.height, params.cell);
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

bool Simulation::advance(Device& device, const SimParams& params, int frame, std::wstring& error) {
	const bool same = generation_ == device.generation() && params == params_;
	const int target = std::max(frame, 0) + make_stepping(params).preroll;
	if ((!same || target < done_) && !restart(device, params, error)) return false;
	for (; done_ < target; done_++, computed_++) {
		clock_.begin(device);
		solver_.step_frame(device, state_);
		clock_.end(device);
		pacer_.submit(device);
		for (double ms = 0.0; clock_.take(device, ms);) times_.push_back(ms);
	}
	return true;
}

} // namespace f2d::sim

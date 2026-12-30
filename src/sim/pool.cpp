#include "sim/pool.h"

#include <algorithm>
#include <chrono>

namespace f2d::sim {

Fluid::Fluid(Pool& pool) : pool_(pool) { pool_.fluids_.push_back(this); }
Fluid::~Fluid() { std::erase(pool_.fluids_, this); }

// 設定の上限を、全体で使ってよい量に収める。足りなければ、描かれていない流体の状態を手放す
CacheLimits Pool::share(Device& device, const Fluid& self, CacheLimits asked) {
	const Device::Free free = device.free();
	const auto divide = [&](double& limit, double left, SteadyLimit& steady, double (Simulation::*used)() const, void (Simulation::*clear)()) {
		double ours = 0.0;
		std::vector<Fluid*> others;
		std::vector<Holder> holders;
		for (Fluid* f : fluids_) {
			ours += (f->simulation.*used)();
			if (f == &self) continue;
			others.push_back(f);
			holders.push_back({ (f->simulation.*used)(), f->drawn_, f->drawn_ > 0 && round_ - f->drawn_ < kActive });
		}
		const Share s = share_out(steady.update(left + ours), limit, holders);
		for (const size_t i : s.empty) (others[i]->simulation.*clear)();
		limit = s.limit;
	};
	divide(asked.vram, free.vram, vram_, &Simulation::vram_bytes, &Simulation::clear_vram);
	divide(asked.memory, free.memory, memory_, &Simulation::memory_bytes, &Simulation::clear_memory);
	return asked;
}

// ほかの流体のVRAMを空ける。空ける物がなければ false
bool Pool::empty_others(const Fluid& self) {
	bool any = false;
	for (Fluid* f : fluids_) {
		if (f == &self || f->simulation.vram_bytes() <= 0.0) continue;
		f->simulation.clear_vram();
		any = true;
	}
	return any;
}

bool Pool::advance(Device& device, Fluid& fluid, const Request& r, std::wstring& error) {
	if (drawing_ != r.drawing || fluid.drawn_ == round_) {	// 同じ流体がまた描かれたときも、次の回と数える
		drawing_ = r.drawing;
		round_++;
		spent_ = 0.0;
	}
	fluid.drawn_ = round_;
	const auto since = [](std::chrono::steady_clock::time_point t) { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t).count(); };
	// 頼まれたフレームだけの変化（動く絵の、今のフレームの記録が増えたときなど）は、設定を変えたとはみなさない
	const int change = fluid.record_ && fluid.record_ != r.record ? first_change(*fluid.record_, *r.record) : kNoChange;
	fluid.changed_ = change <= 0 || change < r.frame;
	const bool dragged = fluid.changed_ && fluid.changed_at_ && since(*fluid.changed_at_) < kDragging;
	fluid.record_ = r.record;
	// 途中の絵の続きや、ドラッグの途中なら、短く待つ。最後まで計算するとき（書き出し）は変えない
	double wait = r.seconds;
	if (r.seconds < Simulation::kNoLimit && dragged) wait = std::min(wait, kDragWait);
	else if (r.seconds < Simulation::kNoLimit && fluid.target_ == r.frame) wait = std::min(wait, kAgain);
	fluid.wait_ = wait - spent_;
	return run(device, fluid, r, error);
}

bool Pool::resume(Device& device, Fluid& fluid, const Request& r, double seconds, std::wstring& error) {
	spent_ += seconds;
	fluid.wait_ -= seconds;
	return run(device, fluid, r, error);
}

bool Pool::run(Device& device, Fluid& fluid, const Request& r, std::wstring& error) {
	const auto begin = std::chrono::steady_clock::now();
	const CacheLimits limits = share(device, fluid, r.limits);
	const auto advance = [&] { return fluid.simulation.advance(device, r.record, r.frame, limits, error, fluid.wait_, r.pictures); };
	const bool ok = advance() || (empty_others(fluid) && advance());  // VRAMが足りないときは、ほかの流体の分を空けてやり直す
	const double used = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
	spent_ += used;
	fluid.wait_ -= used;
	fluid.target_ = ok && !fluid.simulation.done() ? r.frame : -1;
	if (fluid.changed_) fluid.changed_at_ = std::chrono::steady_clock::now();
	return ok;
}

} // namespace f2d::sim

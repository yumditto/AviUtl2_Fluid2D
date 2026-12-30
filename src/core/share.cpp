#include "core/share.h"

#include <algorithm>
#include <numeric>

namespace f2d {

Share share_out(double allowed, double asked, const std::vector<Holder>& others) {
	const auto active = std::count_if(others.begin(), others.end(), [](const Holder& h) { return h.active; });
	Share s;
	s.limit = std::min(asked, allowed / static_cast<double>(active + 1));
	double left = allowed - s.limit;
	for (const auto& h : others) left -= h.used;
	std::vector<size_t> order(others.size());
	std::iota(order.begin(), order.end(), size_t{ 0 });
	std::sort(order.begin(), order.end(), [&](size_t a, size_t b) { return others[a].last < others[b].last; });
	for (const size_t i : order) {
		if (left >= 0.0) break;
		if (others[i].active || others[i].used <= 0.0) continue;
		s.empty.push_back(i);
		left += others[i].used;
	}
	return s;
}

double SteadyLimit::update(double free_with_ours) {
	const double now = std::max(free_with_ours, 0.0) * 0.5;
	// 減ったらすぐに合わせ（少し余裕を取る）、増えたときは2割より多く増えてから合わせる
	if (limit_ <= 0.0 || now < limit_ || now > limit_ * 1.35) limit_ = now * 0.9;
	return limit_;
}

} // namespace f2d

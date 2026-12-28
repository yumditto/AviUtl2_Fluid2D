#include "core/frame_order.h"

namespace f2d {

namespace {
constexpr size_t kKeepRuns = 1000;	// 覚えておく範囲の数（長い再生でもメモリを増やさない）
}

void FrameOrder::add(int frame, uint32_t thread) {
	threads.insert(thread);
	bool joined = false;
	if (calls > 0) {
		const int step = frame - last_;
		if (step == 1) {
			next++;
			if (runs_.size() < kKeepRuns) runs_.back().last = frame;
			joined = true;
		} else if (step == 0) same++;
		else if (step > 1) skip++;
		else back++;
	}
	if (!joined && runs_.size() < kKeepRuns) runs_.push_back({ frame, frame });
	calls++;
	last_ = frame;
}

std::string FrameOrder::runs(int max_runs) const {
	std::string out;
	int n = 0;
	for (const auto& r : runs_) {
		if (n) out += ", ";
		if (n++ >= max_runs) return out + "...";  // ログの %hs で出すので ASCII だけ
		out += std::to_string(r.first);
		if (r.last != r.first) out += "-" + std::to_string(r.last);
	}
	return out;
}

} // namespace f2d

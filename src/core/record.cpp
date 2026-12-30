#include "core/record.h"

#include <algorithm>
#include <cmath>

namespace f2d {

namespace {

struct Move {
	float dx = 0.0f, dy = 0.0f, dx2 = 0.0f, dy2 = 0.0f, dangle = 0.0f;
};

} // namespace

const FrameParams& Record::at(int frame) const {
	return frames[static_cast<size_t>(std::clamp(frame, 0, static_cast<int>(frames.size()) - 1))];
}

void Record::link_motion() {
	const int count = static_cast<int>(frames.size());
	for (size_t k = 0; k < kMaxSources; k++) {
		const auto source = [&](int i) -> SourceParams& { return frames[static_cast<size_t>(i)].sources[k]; };
		const auto move = [&](int i) {	// i-1 から i への動き。範囲の外は0
			Move m;
			if (i < 1 || i >= count) return m;
			const SourceParams &a = source(i - 1), &b = source(i);
			if (a.kind != b.kind || a.body != b.body) return m;	 // 別の物に替わった
			m.dx = b.x - a.x;
			m.dy = b.y - a.y;
			m.dx2 = b.x2 - a.x2;
			m.dy2 = b.y2 - a.y2;
			m.dangle = b.angle - a.angle;
			return m;
		};
		// 前後のフレームがほとんど動いていないのに大きく動いたら、飛び移った（「瞬間移動」など）とみなす
		// 途中の場所には煙を出さず、流れにも伝えない
		constexpr float kJump = 8.0f;
		const auto keep = [](float here, float before, float after) { return std::max(before, after) * kJump >= here; };
		const auto distance = [](const Move& m) { return std::max(std::hypot(m.dx, m.dy), std::hypot(m.dx2, m.dy2)); };
		const auto turn = [](const Move& m) { return std::abs(m.dangle); };
		Move before, here = move(0);
		for (int i = 0; i < count; i++) {
			const Move after = move(i + 1);
			SourceParams& s = source(i);
			const bool moves = keep(distance(here), distance(before), distance(after)), turns = keep(turn(here), turn(before), turn(after));
			s.dx = moves ? here.dx : 0.0f;
			s.dy = moves ? here.dy : 0.0f;
			s.dx2 = moves ? here.dx2 : 0.0f;
			s.dy2 = moves ? here.dy2 : 0.0f;
			s.dangle = turns ? here.dangle : 0.0f;
			before = here;
			here = after;
		}
	}
}

void Record::shorten() {
	while (frames.size() > 1 && frames[frames.size() - 2] == frames.back()) frames.pop_back();
}

int first_change(const Record& a, const Record& b) {
	if (a.setup != b.setup) return 0;
	const int count = static_cast<int>(std::max(a.frames.size(), b.frames.size()));
	for (int i = 0; i < count; i++)
		if (a.at(i) != b.at(i)) return i;
	return kNoChange;
}

} // namespace f2d

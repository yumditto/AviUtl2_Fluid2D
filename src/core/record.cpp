#include "core/record.h"

#include <algorithm>

namespace f2d {

const FrameParams& Record::at(int frame) const {
	return frames[static_cast<size_t>(std::clamp(frame, 0, static_cast<int>(frames.size()) - 1))];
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

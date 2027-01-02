#include "core/record.h"

#include <algorithm>
#include <array>
#include <cmath>

#include "core/motion.h"
#include "core/stepping.h"

namespace f2d {

namespace {

// i-1 から i への動きを、フレームごとに求めて渡す。same(i) が false なら、別の物に替わったので0
// get(i) は、いっしょに動く値（x、y の組の並びか、1つの値）
// 前後のフレームがほとんど動いていないのに大きく動いたら、飛び移った（「瞬間移動」など）とみなして0にする
// 途中の場所には煙を出さず、流れにも伝えない
template <class Same, class Get, class Set>
void link(int count, const Same& same, const Get& get, const Set& set) {
	using Values = decltype(get(0));
	const auto move = [&](int i) {	// 範囲の外は0
		Values m{};
		if (i < 1 || i >= count || !same(i)) return m;
		const Values a = get(i - 1), b = get(i);
		for (size_t n = 0; n < m.size(); n++) m[n] = b[n] - a[n];
		return m;
	};
	const auto distance = [](const Values& m) {
		float most = 0.0f;
		for (size_t n = 0; n < m.size(); n += 2) most = std::max(most, n + 1 < m.size() ? std::hypot(m[n], m[n + 1]) : std::abs(m[n]));
		return most;
	};
	constexpr float kJump = 8.0f;
	Values before{}, here = move(0);
	for (int i = 0; i < count; i++) {
		const Values after = move(i + 1);
		set(i, std::max(distance(before), distance(after)) * kJump >= distance(here) ? here : Values{});
		before = here;
		here = after;
	}
}

} // namespace

void settle(FrameParams& p, bool first) {
	const FrameParams initial;
	// 始まる前の計算は、いつも100%の速さで進める。「速さ」を変えても始まりの絵は同じで、0なら、その絵のまま止まる
	if (first) p.speed = initial.speed;
	if (p.buoyancy == 0.0 && p.weight == 0.0 && p.sheet.melt == 0.0f) p.up = initial.up;
	if (p.wind == 0.0) p.wind_direction = initial.wind_direction;
	if (p.sheet.melt == 0.0f && p.turbulence == 0.0 && p.sheet.flow == 0.0f) p.turb_seed = initial.turb_seed;	 // しずくの模様にも使う
	if (p.turbulence == 0.0 && p.sheet.flow == 0.0f) {
		p.turb_size = initial.turb_size;
		p.turb_change = initial.turb_change;
		p.turb_detail = initial.turb_detail;
		p.turb_inside = initial.turb_inside;
		p.turb_clock = 0.0;
	}
	for (ForceParams& force : p.forces) {
		if (force.strength == 0.0f) force = {};
		if (force.kind != ForceKind::Wind) force.direction = ForceParams{}.direction;
	}
}

bool drifts(const FrameParams& p) { return p.speed != 1.0 || ((p.turbulence != 0.0 || p.sheet.flow != 0.0f) && p.turb_change != 1.0); }

const FrameParams& Record::at(int frame) const {
	return frames[static_cast<size_t>(std::clamp(frame, 0, static_cast<int>(frames.size()) - 1))];
}

void Record::link_motion() {
	const int count = static_cast<int>(frames.size());
	// items は sources か obstacles。その k 番目を、フレームごとに見る
	const auto each = [&](auto items, size_t k, const auto& get, const auto& set) {
		const auto item = [&](int i) -> auto& { return (frames[static_cast<size_t>(i)].*items)[k]; };
		link(count, [&](int i) { return item(i - 1).kind == item(i).kind && item(i - 1).body == item(i).body; }, [&](int i) { return get(item(i)); },
			 [&](int i, const auto& move) { set(item(i), move); });
	};
	for (size_t k = 0; k < kMaxSources; k++) {
		using S = SourceParams;
		each(&FrameParams::sources, k, [](const S& s) { return std::array{ s.x, s.y, s.x2, s.y2 }; }, [](S& s, const auto& m) { s.dx = m[0], s.dy = m[1], s.dx2 = m[2], s.dy2 = m[3]; });
		each(&FrameParams::sources, k, [](const S& s) { return std::array{ s.angle }; }, [](S& s, const auto& m) { s.dangle = m[0]; });
	}
	for (size_t k = 0; k < kMaxObstacles; k++) {
		using O = ObstacleParams;
		each(&FrameParams::obstacles, k, [](const O& o) { return std::array{ o.x, o.y }; }, [](O& o, const auto& m) { o.dx = m[0], o.dy = m[1]; });
		each(&FrameParams::obstacles, k, [](const O& o) { return std::array{ o.width, o.height }; }, [](O& o, const auto& m) { o.dwidth = m[0], o.dheight = m[1]; });
		each(&FrameParams::obstacles, k, [](const O& o) { return std::array{ o.angle }; }, [](O& o, const auto& m) { o.dangle = m[0]; });
	}
	if (setup.map) link_sheet();
	const double time = make_stepping(setup).frame_time;
	double clock = 0.0, turb_clock = 0.0;
	for (int i = 0; i < count; i++) {
		FrameParams& p = frames[static_cast<size_t>(i)];
		settle(p, i == 0);
		if (i > 0) {
			clock += (p.speed - 1.0) * time;
			turb_clock += (p.speed * p.turb_change - 1.0) * time;
		}
		p.clock = clock;
		p.turb_clock = p.turbulence != 0.0 || p.sheet.flow != 0.0f ? turb_clock : 0.0;
		const auto now = wind_of(p), before = i > 0 ? wind_of(frames[static_cast<size_t>(i) - 1]) : now;
		p.gust_x = now[0] - before[0];
		p.gust_y = now[1] - before[1];
	}
}

// 「流体化」した絵の、前のフレームの置き方を入れる
void Record::link_sheet() {
	const int count = static_cast<int>(frames.size());
	const auto sheet = [&](int i) -> SheetParams& { return frames[static_cast<size_t>(i)].sheet; };
	for (int i = 0; i < count; i++) {
		sheet(i).from = sheet(std::max(i - 1, 0)).pose;
		sheet(i).leap = false;
	}
	// 位置、大きさ、角度のどれかが飛び移ったら、全部が飛び移ったとみなす
	const auto check = [&](const auto& get) {
		link(count, [](int) { return true; }, [&](int i) { return get(sheet(i).pose); }, [&](int i, const auto& move) {
			if (i > 0 && move == decltype(get(Pose{})){} && get(sheet(i).pose) != get(sheet(i).from)) sheet(i).leap = true;
		});
	};
	check([](const Pose& p) { return std::array{ p.x, p.y }; });
	check([](const Pose& p) { return std::array{ p.scale_x, p.scale_y }; });
	check([](const Pose& p) { return std::array{ p.angle }; });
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

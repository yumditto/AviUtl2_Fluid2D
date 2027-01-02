// 「流体化」（流れマップ）のテスト
#include <algorithm>
#include <limits>
#include <memory>

#include "core/sheet.h"
#include "gpu_test_tools.h"
#include "sim/look.h"

namespace {

constexpr int kWidth = 320, kHeight = 240;

// 画素ごとに色の違う絵。縦と横に濃淡が変わり、8px の市松がある
std::array<float, 4> pattern(double x, double y, int width, int height) {
	const double check = (static_cast<int>(x * width / 8) + static_cast<int>(y * height / 8)) % 2 ? 1.0 : 0.3;
	return { static_cast<float>(x * check), static_cast<float>(y * check), static_cast<float>(check), 1.0f };
}

struct Melting {
	Device device;
	std::wstring error;
	std::optional<StateScope> scope;
	Pictures pictures;
	Look look;
	ComPtr<ID3D11Texture2D> picture, screen;
	ComPtr<ID3D11ShaderResourceView> view;
	UINT width = 0, height = 0;

	// 絵の大きさ
	Melting(ID3D11Device* d3d, UINT w, UINT h) : width(w), height(h) {
		CHECK(device.attach(d3d, error));
		scope.emplace(device);
		picture = paint(device, w, h, [&](double x, double y) { return pattern(x, y, static_cast<int>(w), static_cast<int>(h)); });
		CHECK(SUCCEEDED(d3d->CreateShaderResourceView(picture.Get(), nullptr, &view)));
		screen = create_image(d3d, kWidth, kHeight, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
		CHECK(ok(pictures.add(device, 1, picture.Get(), Channel::Alpha, 1.0, -1, error), error));
	}
	bool run(Simulation& s, const Record& r, int frame) {
		const auto linked = std::make_shared<Record>(r);
		linked->link_motion();
		return ok(s.advance(device, linked, frame, {}, error, Simulation::kNoLimit, &pictures) && s.done(), error);
	}
	Pixels draw(Simulation& s, const Record& r, int frame, double restore = 0.0, double left = 1.0, bool goes_on = false, bool map = false, double bleed = 0.0) {
		SheetLook l;
		l.bleed = bleed;
		l.picture = view.Get();
		l.width = width;
		l.height = height;
		l.pose = r.at(frame).sheet.pose;
		l.restore = restore;
		l.left = left;
		l.goes_on = goes_on;
		Pixels out;
		CHECK(ok(look.draw_sheet(device, s.solver(), s.state(), l, map, screen.Get(), error) && read_texture(device, screen.Get(), out, error), error));
		return out;
	}
	Pixels original() {
		Pixels out;
		CHECK(ok(read_texture(device, picture.Get(), out, error), error));
		return out;
	}
};

// 絵を溶かす設定。picture が0なら、画面の全体が絵
Record melting_record(uint64_t picture = 1) {
	Record r;
	r.setup.width = kWidth;
	r.setup.height = kHeight;
	r.setup.map = true;
	r.setup.preroll = 0.0;
	FrameParams& p = r.frames[0];
	p.sources[0].kind = SourceKind::None;
	p.fade = 0.0;
	p.turbulence = 0.3;
	p.sheet.picture = picture;
	p.sheet.melt = 0.5f;
	return r;
}
// frame ごとに値を入れる
void vary(Record& r, int count, const std::function<void(FrameParams&, int)>& change) {
	r.frames.resize(static_cast<size_t>(count), r.frames[0]);
	for (int i = 0; i < count; i++) change(r.frames[static_cast<size_t>(i)], i);
	r.link_motion();
}
bool all_finite(const std::vector<float>& values) {
	return std::all_of(values.begin(), values.end(), [](float v) { return std::isfinite(v); });
}
// 絵の置いてある所の中と外で、元の絵とちょうど同じか
bool exact(const Pixels& drawn, const Pixels& original, int left, int top) {
	for (UINT y = 0; y < drawn.height; y++)
		for (UINT x = 0; x < drawn.width; x++)
			for (UINT c = 0; c < 4; c++) {
				const int px = static_cast<int>(x) - left, py = static_cast<int>(y) - top;
				const bool inside = px >= 0 && py >= 0 && px < static_cast<int>(original.width) && py < static_cast<int>(original.height);
				if (drawn.at(x, y, c) != (inside ? original.at(static_cast<UINT>(px), static_cast<UINT>(py), c) : 0.0f)) return false;
			}
	return true;
}

// 画面の中の、不透明度の合計と、その真ん中
struct Ink {
	double sum = 0.0, x = 0.0, y = 0.0;
};
Ink ink_of(const Pixels& p) {
	Ink i;
	for (UINT y = 0; y < p.height; y++)
		for (UINT x = 0; x < p.width; x++) {
			const double a = p.at(x, y, 3);
			i.sum += a, i.x += a * x, i.y += a * y;
		}
	i.x /= i.sum, i.y /= i.sum;
	return i;
}
} // namespace

// にじみ：元の位置から離れた所ほど広がる。流れていない所と復元度100%は、元の絵のまま。0%では何もしない
void test_sheet_bleed(ID3D11Device* d3d) {
	Melting m(d3d, 100, 60);
	Record r = melting_record();
	r.frames[0].sheet.flow = 1.0f;
	const Pixels original = m.original();
	const int left = kWidth / 2 - 50, top = kHeight / 2 - 30;
	Simulation s;
	CHECK(m.run(s, r, 0) && exact(m.draw(s, r, 0, 0.0, 1.0, false, false, 1.0), original, left, top));
	// となりの画素との差の合計。にじむほど小さい
	const auto rough = [](const Pixels& p) {
		double sum = 0.0;
		for (UINT y = 0; y < p.height; y++)
			for (UINT x = 1; x < p.width; x++) sum += std::abs(p.at(x, y, 3) - p.at(x - 1, y, 3));
		return sum;
	};
	CHECK(m.run(s, r, 60));
	const Pixels plain = m.draw(s, r, 60), some = m.draw(s, r, 60, 0.0, 1.0, false, false, 0.3), full = m.draw(s, r, 60, 0.0, 1.0, false, false, 1.0);
	const Ink a = ink_of(plain), b = ink_of(some), c = ink_of(full);
	std::printf("にじみ 0・30・100%%：隣との差 %.0f・%.0f・%.0f、不透明度の合計の比 %.3f・%.3f\n", rough(plain), rough(some), rough(full), b.sum / a.sum, c.sum / a.sum);
	CHECK(rough(some) < 0.95 * rough(plain) && rough(full) < 0.8 * rough(plain));
	CHECK(std::abs(b.sum / a.sum - 1.0) < 0.1 && std::abs(c.sum / a.sum - 1.0) < 0.15);
	CHECK(all_finite(full.values) && *std::min_element(full.values.begin(), full.values.end()) >= 0.0f);
	CHECK(exact(m.draw(s, r, 60, 1.0, 1.0, false, false, 1.0), original, left, top));
	CHECK(m.draw(s, r, 60, 0.0, 1.0, false, true, 1.0).values == m.draw(s, r, 60, 0.0, 1.0, false, true).values);  // 流れマップの表示には効かない
}

// 復元度100%なら、どれだけ溶けたあとでも、全部の画素が元の絵と同じ。始まる前と、力がないときも同じ
void test_sheet_keep(ID3D11Device* d3d) {
	for (const bool full : { true, false }) {
		Melting m(d3d, full ? kWidth : 100, full ? kHeight : 60);
		Record r = melting_record(full ? 0 : 1);
		r.frames[0].sheet.flow = 1.0f;
		r.frames[0].sheet.pose.x = full ? 0.0f : 30.0f;
		r.frames[0].sheet.pose.y = full ? 0.0f : -20.0f;
		const int left = full ? 0 : kWidth / 2 - 50 + 30, top = full ? 0 : kHeight / 2 - 30 - 20;
		const Pixels original = m.original();
		r.setup.begin = 10;
		Simulation s;
		CHECK(m.run(s, r, 10) && exact(m.draw(s, r, 10, 0.0, 1.0, full), original, left, top));	// 動き始める前
		CHECK(m.run(s, r, 70));
		const Pixels melted = m.draw(s, r, 70, 0.0, 1.0, full);
		CHECK(!exact(melted, original, left, top));
		CHECK(exact(m.draw(s, r, 70, 1.0, 1.0, full), original, left, top));
		CHECK(exact(m.draw(s, r, 70, 1.0, 0.2, full), original, left, top));  // 薄くなったあとでも戻る
		// 途中では、元の絵に近づいていく
		const auto apart = [&](const Pixels& p) {  // 市松の模様の細かさより大きい、32px ごとの平均で比べる
			const Pixels right = m.draw(s, r, 70, 1.0, 1.0, full);
			double sum = 0.0;
			for (UINT top = 0; top + 32 <= p.height; top += 16)
				for (UINT side = 0; side + 32 <= p.width; side += 16)
					for (UINT c = 0; c < 4; c++) {
						double d = 0.0;
						for (UINT y = top; y < top + 32; y++)
							for (UINT x = side; x < side + 32; x++) d += p.at(x, y, c) - right.at(x, y, c);
						sum += std::abs(d) / 1024.0;
					}
			return sum;
		};
		const double d0 = apart(melted), d90 = apart(m.draw(s, r, 70, 0.9, 1.0, full)), d99 = apart(m.draw(s, r, 70, 0.99, 1.0, full));
		std::printf("元の絵との差：復元度0%% %.2f、90%% %.2f、99%% %.2f\n", d0, d90, d99);
		CHECK(d90 < d0 && d99 < d90 * 0.3 && d99 > 0.0);
		// 力がなければ、ずっと元の絵のまま
		Record still = calm(r);
		still.frames[0].sheet.melt = still.frames[0].sheet.flow = 0.0f;
		CHECK(m.run(s, still, 70) && exact(m.draw(s, still, 70, 0.0, 1.0, full), original, left, top));
		// 「速さ」が0でも止まったまま
		Record stopped = r;
		stopped.frames.resize(2, r.frames[0]);	// 最初のフレームの「速さ」は、いつも100%とみなす
		stopped.frames[1].speed = 0.0;
		CHECK(m.run(s, stopped, 70) && exact(m.draw(s, stopped, 70, 0.0, 1.0, full), original, left, top));
	}
}

// 溶けた絵は下へ落ち、量は大きくは変わらない。薄くなる時間と、流れマップの表示
void test_sheet_melt(ID3D11Device* d3d) {
	Melting m(d3d, 120, 50);
	Record r = melting_record();
	r.frames[0].sheet.pose.y = -40.0f;
	r.frames[0].turbulence = 0.1;
	Simulation s;
	CHECK(m.run(s, r, 0));
	const Ink first = ink_of(m.draw(s, r, 0));
	double before = first.y;
	for (const int frame : { 15, 30, 45 }) {
		CHECK(m.run(s, r, frame));
		const Pixels p = m.draw(s, r, frame);
		const Ink now = ink_of(p);
		std::printf("%d フレーム：真ん中は %.1f px 下、絵の量は始まりの %.2f 倍\n", frame, now.y - first.y, now.sum / first.sum);
		CHECK(now.y > before + 2.0 && std::abs(now.sum / first.sum - 1.0) < 0.2);
		CHECK(all_finite(p.values));
		before = now.y;
	}
	const Pixels whole = m.draw(s, r, 45), faded = m.draw(s, r, 45, 0.0, 0.25);
	CHECK(std::abs(ink_of(faded).sum / ink_of(whole).sum - 0.25) < 0.01);
	const Pixels map = m.draw(s, r, 45, 0.0, 1.0, false, true);
	CHECK(map.values != whole.values && map.at(1, 1, 3) == 1.0f);
	// 上の向きを逆にすると、上へ
	r.frames[0].up = 90.0;
	r.frames[0].sheet.pose.y = 40.0f;
	CHECK(m.run(s, r, 0));
	const Ink low = ink_of(m.draw(s, r, 0));
	CHECK(m.run(s, r, 45) && ink_of(m.draw(s, r, 45)).y < low.y - 5.0);
}

// 絵が動くとき：あまり溶けていなければ付いて行き、大きく流れた物はその場に残る。飛び移ったときは、全部が一緒に移る
void test_sheet_move(ID3D11Device* d3d) {
	Melting m(d3d, 80, 50);
	// 力がなければ、どう動かしても、置いた所に元の絵が出る
	Record calm_move = calm(*std::make_unique<Record>(melting_record()));
	calm_move.frames[0].sheet.melt = 0.0f;
	vary(calm_move, 30, [](FrameParams& p, int i) {
		p.sheet.pose.x = -90.0f + 6.0f * static_cast<float>(i);
		p.sheet.pose.angle = 3.0f * static_cast<float>(i);
		p.sheet.pose.scale_x = 1.0f + 0.02f * static_cast<float>(i);
	});
	Simulation s;
	CHECK(m.run(s, calm_move, 29));
	float most = 0.0f;
	const Pixels still = read(m.device, s.state().warp);
	for (UINT y = 0; y < still.height; y++)
		for (UINT x = 0; x < still.width; x++) most = std::max(most, std::hypot(still.at(x, y, 0), still.at(x, y, 1)));
	std::printf("力なしで動かしたときの、ずれの最大 %.5f px\n", most);
	CHECK(most < 0.01f);

	// 溶かしてから、速く動かす
	const auto moved = [&](float flow, bool leap) {
		Record r = melting_record();
		r.frames[0].sheet.melt = 0.0f;
		r.frames[0].sheet.flow = flow;
		vary(r, 51, [&](FrameParams& p, int i) { p.sheet.pose.x = i <= 30 ? -90.0f : leap ? 90.0f : std::min(-90.0f + 12.0f * static_cast<float>(i - 30), 90.0f); });
		CHECK(r.frames[31].sheet.leap == leap);
		CHECK(m.run(s, r, 50));
		const Pixels p = m.draw(s, r, 50);
		double tail = 0.0;	// 絵の置いてある所（x = 210〜290）より、後ろにある量
		for (UINT y = 0; y < p.height; y++)
			for (UINT x = 0; x < 170; x++) tail += p.at(x, y, 3);
		return tail / ink_of(p).sum;
	};
	const double little = moved(0.3f, false), much = moved(10.0f, false), leapt = moved(10.0f, true);
	std::printf("動かしたあと、後ろに残った割合：弱く流した %.2f、強く流した %.2f、飛び移った %.2f\n", little, much, leapt);
	CHECK(little < 0.01 && much > 0.05 && leapt < 0.01);
}

namespace {

// 絵を動かしながら、力の場も効かせる
Record busy_sheet() {
	Record r = melting_record();
	r.setup.begin = 0;
	r.setup.borders = kTunnel;
	FrameParams& f = r.frames[0];
	f.sheet.flow = 1.0f;
	f.forces[0].kind = ForceKind::Swirl;
	f.forces[1].kind = ForceKind::Push;
	f.forces[1].x = 100.0f;
	vary(r, 40, [](FrameParams& p, int i) {
		const float t = static_cast<float>(i);
		p.sheet.pose = { i < 20 ? 9.0f * t - 60.0f : -80.0f, 2.0f * t - 30.0f, 1.0f + 0.03f * t, 1.0f, 4.0f * t };
	});
	return r;
}

} // namespace

void test_sheet_order(ID3D11Device* d3d) {
	Melting m(d3d, 90, 50);
	check_order(m.device, busy_sheet(), &m.pictures);
}
void test_sheet_order_solid(ID3D11Device* d3d) {
	Melting m(d3d, 90, 50);
	Record r = busy_sheet();
	r.setup.solid = true;
	for (size_t i = 0; i < r.frames.size(); i++) {
		auto& o = r.frames[i].obstacles;
		o[0].kind = ObstacleKind::Circle;
		o[0].width = 60.0f;
		o[0].x = static_cast<float>(i) * 5.0f - 60.0f;
		o[1].kind = ObstacleKind::Box;
		o[1].y = 50.0f;
	}
	r.link_motion();
	check_order(m.device, r, &m.pictures);
}

// 極端な値でも、絵と状態が壊れない
void test_sheet_extreme(ID3D11Device* d3d) {
	Melting m(d3d, 90, 50);
	Record strong = melting_record();
	strong.setup.cell = 4.0;
	strong.setup.texel = 2.0;
	strong.setup.rate = 10;
	strong.setup.substeps = 1;
	strong.frames[0].sheet.melt = strong.frames[0].sheet.flow = 10.0f;
	strong.frames[0].swirl = strong.frames[0].turbulence = 1.0;
	Record wild = strong;
	vary(wild, 40, [](FrameParams& p, int i) {
		const float side = i % 2 ? 1.0f : -1.0f;
		p.sheet.pose = { side * 5000.0f * static_cast<float>(i % 5), side * 300.0f, i % 7 ? side * 50.0f : 0.0f, i % 3 ? 0.0f : 1.0f, 179.0f * static_cast<float>(i) };
		p.speed = i % 4 ? 4.0 : 0.0;
	});
	Record pushed = strong;
	pushed.setup.borders = kLoops;
	for (ForceParams& f : pushed.frames[0].forces) f.kind = ForceKind::Push, f.strength = 10.0f;
	Record closed = wild;
	closed.setup.borders = kWalls;
	closed.setup.solid = true;
	closed.frames[0].obstacles[0].kind = ObstacleKind::Circle;
	for (const Record& r : { strong, wild, pushed, closed }) {
		Simulation s;
		bool whole = true;
		for (const int frame : { 1, 7, 20, 39, 60 }) {
			CHECK(m.run(s, r, frame));
			const Saved saved = save(m.device, s);
			whole = whole && all_finite(saved.velocity) && all_finite(saved.smoke);
			for (const double restore : { 0.0, 0.5 })
				for (const bool map : { false, true }) whole = whole && all_finite(m.draw(s, r, frame, restore, 1.0, frame % 2 == 0, map).values);
		}
		CHECK(whole);
	}
}

namespace {

// 長く流しても、絵が残る：閉じた画面の中で、絵の量と、色の平均が大きくは変わらない
void check_long(ID3D11Device* d3d, UINT width, UINT height) {
	const bool full = width == kWidth;
	Melting m(d3d, width, height);
	Record r = melting_record(full ? 0 : 1);
	r.setup.borders = kWalls;
	r.setup.rate = 30;
	r.setup.cell = 4.0;
	r.setup.texel = 2.0;
	r.frames[0].sheet.melt = 0.0f;
	r.frames[0].sheet.flow = 5.0f;
	const auto sums = [](const Pixels& p) {
		std::array<double, 4> sum{};
		for (size_t i = 0; i < p.values.size(); i++) sum[i % 4] += p.values[i];
		return sum;
	};
	Simulation s;
	CHECK(m.run(s, r, 0));
	const auto first = sums(m.draw(s, r, 0, 0.0, 1.0, full));
	for (const int second : { 2, 5, 10, 20 }) {
		CHECK(m.run(s, r, second * 30));
		const Pixels p = m.draw(s, r, second * 30, 0.0, 1.0, full);
		const auto now = sums(p);
		float least = 1.0f;
		for (size_t i = 3; i < p.values.size(); i += 4) least = std::min(least, p.values[i]);
		std::printf("%2d 秒後：赤 %.2f、緑 %.2f、青 %.2f、不透明度 %.2f 倍。いちばん薄い所 %.3f\n", second, now[0] / first[0], now[1] / first[1], now[2] / first[2], now[3] / first[3], least);
		for (size_t c = 0; c < 4; c++) CHECK(now[c] / first[c] > 0.8 && now[c] / first[c] < (full ? 1.2 : 1.8));	 // どこから来たかを丸い範囲で近似するので、小さい絵では増えて見える
		if (full) CHECK(least > 0.999f);  // 画面の全体に掛けたときは、穴があかない
	}
}

} // namespace

void test_sheet_long(ID3D11Device* d3d) { check_long(d3d, 160, 100); }
void test_sheet_long_full(ID3D11Device* d3d) { check_long(d3d, kWidth, kHeight); }

namespace {

// 絵を出し続ける設定。絵の番号は2
Record emitting_record(Melting& m) {
	CHECK(ok(m.pictures.add(m.device, 2, m.picture.Get(), Channel::Color, 1.0, -1, m.error), m.error));
	Record r = melting_record(0);
	r.setup.map = false;
	r.setup.dye = r.setup.tint = true;
	return r;
}
// 絵の置き方のとおりに、発生源を置く
void put_sources(Record& r) {
	for (FrameParams& p : r.frames) {
		p.sources[0] = sheet_source(p.sheet.pose);
		p.sources[0].picture = 2;
		p.sources[0].body = 1;
	}
}

} // namespace

// 絵を出し続ける：絵はその場に残り、同じ色が下へ流れる。復元度100%なら元の絵のまま。薄くなる時間で、先から消える
void test_sheet_emit(ID3D11Device* d3d) {
	Melting m(d3d, 120, 50);
	m.picture = paint(m.device, 120, 50, [](double, double) { return std::array{ 0.8f, 0.4f, 0.2f, 1.0f }; });
	m.view.Reset();
	CHECK(SUCCEEDED(d3d->CreateShaderResourceView(m.picture.Get(), nullptr, &m.view)));
	Record r = emitting_record(m);
	r.frames[0].sheet.pose.y = -60.0f;
	r.frames[0].sheet.melt = 1.0f;
	put_sources(r);
	r.setup.begin = 5;
	const int left = kWidth / 2 - 60, top = kHeight / 2 - 25 - 60;
	const Pixels original = m.original();
	Simulation s;
	CHECK(m.run(s, r, 5) && exact(m.draw(s, r, 5), original, left, top));
	double before = ink_of(m.draw(s, r, 5)).sum;
	for (const int frame : { 25, 45 }) {
		CHECK(m.run(s, r, frame));
		const Pixels p = m.draw(s, r, frame);
		const double now = ink_of(p).sum;
		std::printf("%d フレーム：絵の量は、前の %.2f 倍\n", frame, now / before);
		CHECK(now > before * 1.1 && all_finite(p.values));
		before = now;
		bool stays = true, colored = true;
		for (UINT y = 0; y < p.height; y++)
			for (UINT x = 0; x < p.width; x++) {
				const int px = static_cast<int>(x) - left, py = static_cast<int>(y) - top;
				const float a = p.at(x, y, 3);
				if (px >= 0 && py >= 0 && px < 120 && py < 50) {
					for (UINT c = 0; c < 4; c++) stays = stays && p.at(x, y, c) == original.at(0, 0, c);
				} else if (a > 0.1f) {
					colored = colored && a <= 1.0f && std::abs(p.at(x, y, 0) / a - 0.8f) < 0.02f && std::abs(p.at(x, y, 1) / a - 0.4f) < 0.02f && std::abs(p.at(x, y, 2) / a - 0.2f) < 0.02f;
				}
			}
		CHECK(stays && colored);
	}
	CHECK(exact(m.draw(s, r, 45, 1.0), original, left, top));
	// にじみ：流れた色だけが広がり、量も色も変わらない。今の絵は、はっきりしたまま
	const Pixels spread = m.draw(s, r, 45, 0.0, 1.0, false, false, 1.0);
	bool kept = true;
	for (UINT y = 0; y < 50; y++)
		for (UINT x = 0; x < 120; x++)
			for (UINT c = 0; c < 4; c++) kept = kept && spread.at(static_cast<UINT>(left) + x, static_cast<UINT>(top) + y, c) == original.at(0, 0, c);
	std::printf("にじませたとき：絵の量は %.2f 倍\n", ink_of(spread).sum / before);
	CHECK(kept && all_finite(spread.values) && std::abs(ink_of(spread).sum / before - 1.0) < 0.1 && spread.values != m.draw(s, r, 45).values);
	const double half = ink_of(m.draw(s, r, 45, 0.5)).sum, all = 120.0 * 50.0;
	CHECK(std::abs((half - all) / (before - all) - 0.5) < 0.05);	 // 流れた分が半分になる
	CHECK(s.state().heat.texture == nullptr);
	r.frames[0].fade = 0.5;
	CHECK(m.run(s, r, 45) && ink_of(m.draw(s, r, 45)).sum < before * 0.95);
	// 「シード」で、しずくの形が変わる
	const Pixels one = m.draw(s, r, 45);
	r.frames[0].turb_seed = 1.0;
	CHECK(m.run(s, r, 45) && m.draw(s, r, 45).values != one.values);
}

// 動く絵と、動く障害物でも、どの順番で計算しても同じ
void test_sheet_emit_order(ID3D11Device* d3d) {
	Melting m(d3d, 90, 50);
	Record r = emitting_record(m);
	r.frames = busy_sheet().frames;
	put_sources(r);
	r.setup.solid = true;
	for (size_t i = 0; i < r.frames.size(); i++) {
		auto& o = r.frames[i].obstacles;
		o[0].kind = ObstacleKind::Circle;
		o[0].width = 60.0f;
		o[0].x = static_cast<float>(i) * 5.0f - 60.0f;
	}
	r.link_motion();
	check_order(m.device, r, &m.pictures);
}

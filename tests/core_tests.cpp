// core の単体テスト
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "core/alias.h"
#include "core/checkpoint.h"
#include "core/emission.h"
#include "core/grid.h"
#include "core/half.h"
#include "core/motion.h"
#include "core/obstacles.h"
#include "core/past.h"
#include "core/placement.h"
#include "core/record.h"
#include "core/share.h"
#include "core/sheet.h"
#include "core/stepping.h"

namespace {

int g_failed = 0, g_passed = 0;

#define CHECK(condition)                                                     \
	do {                                                                     \
		if (condition) {                                                     \
			g_passed++;                                                      \
		} else {                                                             \
			g_failed++;                                                      \
			std::fprintf(stderr, "NG: %s:%d %s\n", __FILE__, __LINE__, #condition); \
		}                                                                    \
	} while (0)

void test_alias() {
	using namespace f2d;
	const Alias a = parse_alias(
		"[Object]\r\nframe=0,80\r\n[Object.0]\r\neffect.name=図形\r\n図形の種類=円\r\nサイズ=100,200,直線移動\r\neffect.id=3\r\n[Object.1]\r\neffect.name=標準描画\r\nX=0.00\r\n式=a=b\r\n");
	CHECK(a.head.size() == 1 && a.head[0].key == "frame" && a.head[0].value == "0,80");
	CHECK(a.effects.size() == 2);
	CHECK(a.effects[0].section == "Object.0" && a.effects[0].name == "図形");
	CHECK(a.effects[0].items.size() == 2 && a.effects[0].items[1].value == "100,200,直線移動");  // effect. で始まる物は入れない
	CHECK(a.effects[1].items.size() == 2 && a.effects[1].items[1].key == "式" && a.effects[1].items[1].value == "a=b");
	CHECK(parse_alias("").effects.empty() && parse_alias("\n\n[x]\nabc").head.empty());
	CHECK(parse_alias("effect.name=A").effects.size() == 1);  // 最後の改行も見出しもない

	CHECK(number_like(12.3456, "100.00,200.00,直線移動") == "12.35");
	CHECK(number_like(12.3456, "100,200") == "12");
	CHECK(number_like(-3.0, "-1.5") == "-3.0");
	CHECK(number_like(1.0, "") == "1.00");

	CHECK(hash_text("a") != hash_text("b") && hash_text("abc") == hash_text("abc"));
}

// ずらす・拡大・回すの組み合わせ
void test_placement() {
	using namespace f2d;
	const auto close = [](double a, double b) { return std::abs(a - b) < 1e-9; };
	const Placement outer{ 10.0, 20.0, 2.0, 90.0 }, inner{ 3.0, 4.0, 0.5, -30.0 };
	const Placement both = outer * inner;
	CHECK(close(both.x, 10.0 - 8.0) && close(both.y, 20.0 + 6.0) && close(both.scale, 1.0) && close(both.angle, 60.0));
	const Placement none = both.inverse() * both;
	CHECK(close(none.x, 0.0) && close(none.y, 0.0) && close(none.scale, 1.0) && close(none.angle, 0.0));
	CHECK((Placement{ 0.0, 0.0, 1.0, 300.0 } * Placement{ 0.0, 0.0, 1.0, 300.0 }).angle == 600.0);	// 何周もする動き
	const Placement flat{ 5.0, 0.0, 0.0, 0.0 };
	CHECK(std::isfinite(flat.inverse().x) && flat.inverse().scale == 1.0);
}

// 別のレイヤーの過去の絵の、得方
void test_past() {
	using namespace f2d;
	using How = PastPlan::How;
	const auto plan = [](std::string_view text, std::vector<EffectKind> kinds) { return plan_past(parse_alias(text), kinds); };
	const EffectKind input{ EffectKind::Input, true }, filter{ EffectKind::Filter, true }, off{ EffectKind::Filter, false }, output{ EffectKind::Output, true };
	const std::string shape = "[0]\neffect.name=図形\nサイズ=100\n", moving = "[0]\neffect.name=図形\nサイズ=100.00,200.00,直線移動,0\n", draw = "[9]\neffect.name=標準描画\nX=0.00,50.00,直線移動,0\n";
	const std::string blur = "[1]\neffect.name=ぼかし\n範囲=5\n", odd = "[1]\neffect.name=知らない効果\n範囲=5\n";
	CHECK(plan(shape + draw, { input, output }).how == How::Still);	 // 位置の移動では、絵は変わらない
	CHECK(plan(shape + blur + draw, { input, filter, output }).how == How::Still);
	const PastPlan remake = plan(moving + blur + draw, { input, filter, output });
	CHECK(remake.how == How::Remake && remake.moving.size() == 1 && remake.moving[0].effect == 0 && remake.moving[0].item == 0 && !remake.video);
	CHECK(plan(shape + odd + draw, { input, filter, output }).how == How::Record && !plan(shape + odd + draw, { input, filter, output }).why.empty());
	CHECK(plan(shape + odd + draw, { input, off, output }).how == How::Still);	// 切ってある効果は効かない
	CHECK(plan(shape + draw, { input }).how == How::Record && plan("", {}).how == How::Record && plan(draw, { output }).how == How::Record);
	const auto text = [&](const std::string& speed, const std::string& words) { return plan("[0]\neffect.name=テキスト\n表示速度=" + speed + "\nテキスト=" + words + "\n", { input }).how; };
	CHECK(text("0.00", "10,20個") == How::Still && text("5.00", "あ") == How::Record && text("0.00", "<?mes(1)?>") == How::Record);
	const auto video = [&](const std::string& items) { return plan("[0]\neffect.name=動画ファイル\nファイル=C:\\1,2.mp4\n" + items, { input }); };
	CHECK(video("再生位置=0.00\n再生速度=100.00\n").how == How::Remake && video("").video && video("").moving.empty());
	CHECK(video("再生速度=100.00,50.00,直線移動,0\n").how == How::Record);

	// 絵の中身：位置と、切ってある効果は入れない
	const auto content = [](const std::string& t, std::vector<EffectKind> kinds) { return content_text(parse_alias(t), kinds); };
	CHECK(content(shape + blur + draw, { input, off, output }) == content(shape, { input }) && content(shape + blur, { input, filter }) != content(shape, { input }));

	// 動画の時刻
	VideoTime t{ 2.0, 0.5, false, false };
	CHECK(video_seconds(t, 1.0, 10.0) == 2.5 && video_seconds(t, 16.0, 10.0) < 0.0 && video_seconds(t, 1.0, 0.0) < 0.0);
	t.loops = true;
	CHECK(video_seconds(t, 18.0, 10.0) == 1.0);
	t.moves = true;	 // 再生位置に移動があれば、その値
	CHECK(video_seconds(t, 18.0, 10.0) == 2.0);
	t = { 1.0, -1.0, false, false };
	CHECK(video_seconds(t, 2.0, 10.0) < 0.0);
}

void test_log_values() {
	using namespace f2d;
	// パス（使う人の名前が入る）はログに出さない
	CHECK(value_for_log("C:\\Users\\someone\\movie.mp4") == "(ファイル).mp4");
	CHECK(value_for_log("d:/work/a.b/movie") == "(ファイル)");
	CHECK(value_for_log("\\\\server\\share\\x.png") == "(ファイル).png");
	CHECK(value_for_log("12.5") == "12.5");
	CHECK(value_for_log("あいうえお", 7) == "あい…");  // 文字の途中で切らない
	CHECK(looks_like_path("C:\\a") && !looks_like_path("C:") && !looks_like_path("100"));
}

void test_grid() {
	using namespace f2d;
	const Grid full = make_grid(1920, 1080, 2.0, 1.0);
	CHECK(full.nx == 992 && full.ny == 576 && full.levels == 6 && full.left == 16 && full.top == 16);
	CHECK(full.smoke_x == 1984 && full.smoke_y == 1152);
	for (const int w : { 1, 37, 640, 1280, 1920, 3840, 7680 }) {
		for (const int h : { 1, 20, 480, 1080, 2160, 4320 }) {
			for (const double cell : { 0.5, 1.0, 2.0, 4.0 }) {
				const Grid g = make_grid(w, h, cell, 2.0);
				const int step = 1 << (g.levels - 1);
				CHECK(g.nx % step == 0 && g.ny % step == 0 && g.nx / step <= Grid::kCoarsest && g.ny / step <= Grid::kCoarsest);
				CHECK(g.left >= Grid::kMargin && g.top >= Grid::kMargin);
				CHECK(g.smoke_x * 2.0 == g.nx * cell && g.smoke_y * 2.0 == g.ny * cell && std::fmod(g.left * cell, 2.0) == 0.0);
				CHECK((g.nx - g.left - Grid::kMargin) * cell >= w && (g.ny - g.top - Grid::kMargin) * cell >= h);
			}
		}
	}
}

// 端の扱いごとの升目。閉じた向きは画面にぴったり合い、流れ出る側にだけ余分が付く
void test_borders() {
	using namespace f2d;
	constexpr Border all[] = { Border::Open, Border::Wall, Border::Loop };
	for (const int w : { 1, 37, 640, 1920, 3840 }) {
		for (const int h : { 20, 1080, 2160 }) {
			for (const double cell : { 0.5, 2.0, 4.0 }) {
				for (int i = 0; i < 81; i++) {
					const Borders asked{ all[i % 3], all[i / 3 % 3], all[i / 9 % 3], all[i / 27] };
					const Grid g = make_grid(w, h, cell, 1.0, asked);
					const Borders& b = g.borders;
					const int step = 1 << (g.levels - 1);
					bool good = g.nx > 0 && g.ny > 0 && g.nx % step == 0 && g.ny % step == 0 && g.nx / step <= Grid::kCoarsest && g.ny / step <= Grid::kCoarsest;
					const auto axis = [&](Border low, Border high, Border was_low, Border was_high, int n, double real, double origin, double size, int pixels, double texel) {
						const bool loop = was_low == Border::Loop || was_high == Border::Loop;
						good = good && low == (loop ? Border::Loop : was_low) && high == (loop ? Border::Loop : was_high);
						good = good && std::abs(pixels * texel - n * real) < 1e-6;
						const double before = origin * real, after = n * real - before - size;	// 画面の外の広さ（px）
						good = good && (low == Border::Open ? before >= Grid::kMargin * cell - 1e-6 : std::abs(before) < 1e-6);
						good = good && (high == Border::Open ? after >= Grid::kMargin * cell - cell : std::abs(after) < 1e-6);
						const bool closed = low != Border::Open && high != Border::Open;
						good = good && (closed ? real <= cell + 1e-9 : real == cell) && (!loop || n / step % 2 == 0);
					};
					axis(b.left, b.right, asked.left, asked.right, g.nx, g.cell_x, g.left, w, g.smoke_x, g.texel_x);
					axis(b.top, b.bottom, asked.top, asked.bottom, g.ny, g.cell_y, g.top, h, g.smoke_y, g.texel_y);
					if (!good) std::fprintf(stderr, "%dx%d 升目%.1f 端%d：%dx%d %d段\n", w, h, cell, i, g.nx, g.ny, g.levels);
					CHECK(good);
				}
			}
		}
	}
	const Grid closed = make_grid(1920, 1080, 2.0, 1.0, { Border::Wall, Border::Wall, Border::Wall, Border::Wall });
	CHECK(closed.nx == 960 && closed.ny == 544 && closed.cell_x == 2.0 && closed.cell_y > 1.98);
}

// 発生源が出す時間
void test_emits() {
	using namespace f2d;
	const auto count = [](const SourceParams& s, int from, int to) {	// 60fps で、出しているフレームの数
		int n = 0;
		for (int i = from; i < to; i++) n += emits(s, i / 60.0, (i + 1) / 60.0);
		return n;
	};
	SourceParams s;
	CHECK(count(s, -60, 600) == 660);  // 始まりから出すなら、始まる前の計算でも出す
	s.end = 2.0f;
	CHECK(count(s, -60, 600) == 60 + 120);
	s.start = 1.0f;
	CHECK(count(s, -60, 59) == 0 && count(s, -60, 600) == 61);
	s = {};
	s.timing = Timing::Once;
	s.length = 0.1f;
	s.end = 0.01f;	// 「最初だけ」には効かない
	CHECK(count(s, -60, -1) == 0 && count(s, -60, 600) == 7);
	s.length = 0.0f;
	CHECK(count(s, -60, 600) == 1);	 // 長さが0でも、1回は出す
	s.start = 0.5f;
	CHECK(count(s, -60, 29) == 0 && count(s, -60, 600) == 1);
	s = {};
	s.timing = Timing::Interval;
	s.interval = 0.5f;
	s.length = 0.05f;
	const int once = count(s, 10, 40);
	CHECK(once >= 3 && once <= 5 && count(s, 10, 310) == once * 10 && count(s, -50, -20) == once);
	s.start = 1.0f;
	s.end = 2.0f;
	CHECK(count(s, -60, 59) == 0 && count(s, -60, 600) == once * 2);
	s.length = 9.0f;  // 間隔より長ければ、出し続ける
	s.end = 0.0f;
	CHECK(count(s, 60, 600) == 540);
}

// 発生源の動きの記録と、1回ごとの位置
void test_motion() {
	using namespace f2d;
	Record r;
	r.frames.resize(20);
	for (size_t i = 0; i < 20; i++) r.frames[i].sources[0].x = i < 10 ? static_cast<float>(i) * 30.0f : 270.0f + (i >= 15 ? 400.0f : 0.0f);
	r.link_motion();
	CHECK(r.frames[0].sources[0].dx == 0.0f && r.frames[1].sources[0].dx == 30.0f && r.frames[9].sources[0].dx == 30.0f && r.frames[10].sources[0].dx == 0.0f);
	CHECK(r.frames[15].sources[0].dx == 0.0f && r.frames[15].sources[0].x == 670.0f);	// 飛び移った
	// だんだん速くなる動きは、飛び移りではない
	Record ease;
	ease.frames.resize(20);
	for (size_t i = 0; i < 20; i++) ease.frames[i].sources[0].y = static_cast<float>(i * i * i);
	ease.link_motion();
	bool all = true;
	for (size_t i = 1; i < 20; i++) all = all && ease.frames[i].sources[0].dy == static_cast<float>(i * i * i - (i - 1) * (i - 1) * (i - 1));
	CHECK(all);
	// 後ろだけを変えたら、前は同じまま
	Record other = r;
	for (size_t i = 5; i < 20; i++) other.frames[i].sources[0].x += 10.0f;
	other.link_motion();
	CHECK(first_change(r, other) == 5);

	// 1フレームの中を分けた位置は、前のフレームの位置から今の位置まで続く
	SimSetup setup;
	setup.rate = 30;
	setup.substeps = 3;
	const Grid g = make_grid(setup);
	const FrameParams& p = r.frames[5];
	float at = 960.0f + 120.0f;
	for (int step = 0; step < 3; step++) {
		const Emitter e = make_emitters(setup, g, p, 5, step)[0];
		CHECK(std::abs(e.ax0 - at) < 1e-3f && std::abs(e.ax - (at + 10.0f)) < 1e-3f && e.move_ax == 900.0f);
		CHECK(e.left < e.ax0 - e.radius && e.right > e.ax + e.radius && e.active == 1.0f);
		at = e.ax;
	}
	CHECK(std::abs(at - (960.0f + 150.0f)) < 1e-3f);
	// 分け方が自動なら、速く動くフレームだけ細かくする
	setup.substeps = 0;
	FrameParams fast;
	CHECK(make_stepping(setup, fast).substeps == 4);
	fast.sources[0].dx = 50.0f;
	CHECK(make_stepping(setup, fast).substeps == 4);
	fast.sources[0].dx = -60.0f;
	CHECK(make_stepping(setup, fast).substeps == 5 && std::abs(make_stepping(setup, fast).dt - 1.0 / 150.0) < 1e-12);
	fast.sources[0].dx = 1e9f;
	CHECK(make_stepping(setup, fast).substeps == 8);
	fast.sources[0].kind = SourceKind::Edge;
	CHECK(make_stepping(setup, fast).substeps == 4);
	// 「高品質」は、いつも2回で1組
	setup.fine = true;
	CHECK(make_stepping(setup, fast).substeps == 4);
	fast.sources[0].kind = SourceKind::Point;
	fast.sources[0].dx = -60.0f;
	CHECK(make_stepping(setup, fast).substeps == 6);
	fast.sources[0].kind = SourceKind::Edge;
	setup.substeps = 3;
	CHECK(make_stepping(setup, fast).substeps == 4 && make_stepping(setup).substeps == 4 && std::abs(make_stepping(setup, fast).dt * 4 - make_stepping(setup, fast).frame_time) < 1e-12);
	setup.substeps = 0;
	setup.fine = false;
	// 風が速いフレームも細かくする
	fast.wind = 700.0;
	CHECK(make_stepping(setup, fast).substeps == 4);
	fast.wind = 1000.0;
	CHECK(make_stepping(setup, fast).substeps == 6);
	fast.wind = 5000.0;
	CHECK(make_stepping(setup, fast).substeps == 8);
	setup.substeps = 1;
	fast.sources[0].kind = SourceKind::Point;
	CHECK(make_stepping(setup, fast).substeps == 1);

	// つながる端では、画面の外へ出た発生源が反対側から出る
	setup.borders = { Border::Loop, Border::Open, Border::Loop, Border::Open };
	FrameParams out;
	out.sources[0].x = 1920.0f * 3 + 100.0f;
	const Emitter e = make_emitters(setup, make_grid(setup), out, 0, 0)[0];
	CHECK(std::abs(e.ax - 1060.0f) < 1e-2f && e.left > 0.0f && e.right < 1920.0f);
}

// 障害物の動きの記録と、1回ごとの位置
void test_obstacles() {
	using namespace f2d;
	Record r;
	r.frames.resize(20);
	for (size_t i = 0; i < 20; i++) {
		ObstacleParams& o = r.frames[i].obstacles[1];
		o.kind = ObstacleKind::Box;
		o.x = static_cast<float>(i) * 6.0f + (i >= 15 ? 500.0f : 0.0f);
		o.width = 100.0f + static_cast<float>(i) * 3.0f;
		o.height = 40.0f;
		o.angle = static_cast<float>(i) * 9.0f;
		o.slip = 0.25f;
	}
	r.link_motion();
	const FrameParams& p = r.frames[5];
	const ObstacleParams &o = p.obstacles[1], &jump = r.frames[15].obstacles[1];
	CHECK(o.dx == 6.0f && o.dy == 0.0f && o.dwidth == 3.0f && o.dheight == 0.0f && o.dangle == 9.0f);
	CHECK(jump.dx == 0.0f && jump.dangle == 9.0f && p.obstacles[0] == ObstacleParams{});
	Record other = r;
	for (size_t i = 7; i < 20; i++) other.frames[i].obstacles[1].slip = 0.5f;
	CHECK(first_change(r, other) == 7);

	// 1フレームの中を分けた位置は、前のフレームの位置から今の位置まで続く
	SimSetup setup;
	setup.rate = 30;
	setup.substeps = 3;
	const Grid g = make_grid(setup);
	for (int step = 0; step < 3; step++) {
		const Solid s = make_solids(setup, g, p, step)[1];
		const float done = static_cast<float>(step + 1) / 3.0f, angle = (36.0f + 9.0f * done) / 180.0f * 3.14159265f;
		CHECK(std::abs(s.x - (960.0f + 24.0f + 6.0f * done)) < 1e-3f && s.y == 540.0f && std::abs(s.half_x - (112.0f + 3.0f * done) * 0.5f) < 1e-3f && s.half_y == 20.0f);
		CHECK(std::abs(s.cos - std::cos(angle)) < 1e-5f && std::abs(s.sin - std::sin(angle)) < 1e-5f);
		CHECK(s.move_x == 180.0f && s.move_y == 0.0f && std::abs(s.spin - 270.0f / 180.0f * 3.14159265f) < 1e-4f && std::abs(s.grow_x - 90.0f / (s.half_x * 2.0f)) < 1e-4f && s.grip == 0.75f);
	}
	CHECK(make_solids(setup, g, p, 0)[0].kind == 0 && count_of(make_solids(setup, g, p, 0)) == 2 && count_of({}) == 0);

	// 絵の大きさが分からない間は、ない物とみなす。「反転」は、外側
	FrameParams layer;
	layer.obstacles[0].kind = ObstacleKind::Layer;
	layer.obstacles[0].invert = true;
	layer.obstacles[0].width = -1.0f;
	CHECK(make_solids(setup, g, layer, 0)[0].kind == 0);
	const Solid s = make_solids(setup, g, layer, 0, { ShapeSize{ 30.0f, 20.0f, 64, 44 } })[0];
	CHECK(s.kind == static_cast<int>(ObstacleKind::Layer) && s.half_x == -30.0f && s.half_y == 20.0f && s.side == -1.0f && s.columns == 64 && s.rows == 44);

	// 分け方が自動なら、速く動くフレームだけ細かくする
	setup.substeps = 0;
	FrameParams fast;
	fast.obstacles[0].kind = ObstacleKind::Circle;
	CHECK(make_stepping(setup, fast).substeps == 4);
	fast.obstacles[0].dx = static_cast<float>(setup.cell) * 2.0f * 5.0f;
	CHECK(make_stepping(setup, fast).substeps == 5);
	fast.obstacles[0].dx = 1e9f;
	CHECK(make_stepping(setup, fast).substeps == 8);
	fast.obstacles[0].kind = ObstacleKind::None;
	CHECK(make_stepping(setup, fast).substeps == 4);
}

void test_stepping() {
	using namespace f2d;
	const auto substeps = [](int rate, int scale) {
		SimSetup p;
		p.rate = rate;
		p.scale = scale;
		return make_stepping(p).substeps;
	};
	CHECK(substeps(60, 1) == 2 && substeps(60000, 1001) == 2 && substeps(120, 1) == 1 && substeps(120000, 1001) == 1);
	CHECK(substeps(30, 1) == 4 && substeps(30000, 1001) == 4 && substeps(24, 1) == 5 && substeps(24000, 1001) == 5 && substeps(10, 1) == 12);
	SimSetup p;
	p.rate = 30;
	p.substeps = 4;
	p.preroll = 1.5;
	const Stepping s = make_stepping(p);
	CHECK(s.substeps == 4 && s.preroll == 45 && s.dt == 1.0 / 30.0 / 4.0);
	CHECK(keep_ratio(0.0, 1.0) == 1.0);
	CHECK(std::abs(keep_ratio(2.0, 2.0) - 0.01) < 1e-12 && std::abs(keep_ratio(2.0, 1.0) - 0.1) < 1e-12);
}

// 流れの時計：「速さ」と、乱流の「変化」
void test_clocks() {
	using namespace f2d;
	Record r;
	r.setup.rate = 30;
	r.frames.resize(20);
	r.link_motion();
	r.shorten();
	CHECK(r.frames.size() == 1 && r.frames[0].clock == 0.0 && r.frames[0].turb_clock == 0.0 && !drifts(r.frames[0]));  // 100%なら、1フレーム分で足りる
	r.frames.resize(20, r.frames[0]);
	for (size_t i = 0; i < 20; i++) {
		r.frames[i].speed = i < 10 ? 0.5 : 1.0;
		r.frames[i].turb_change = 2.0;
	}
	CHECK(drifts(r.frames[0]));
	r.link_motion();
	const double time = 1.0 / 30.0;
	CHECK(r.frames[0].speed == 1.0 && r.frames[0].clock == 0.0);  // 始まりのフレームまでは、いつも100%
	CHECK(std::abs(r.frames[9].clock + 4.5 * time) < 1e-12 && std::abs(r.frames[19].clock + 4.5 * time) < 1e-12);
	CHECK(std::abs(r.frames[9].turb_clock) < 1e-12 && std::abs(r.frames[19].turb_clock - 10.0 * time) < 1e-12);
	const Record once = r;
	r.link_motion();
	CHECK(first_change(once, r) == kNoChange);	 // 2回呼んでも同じ
	// 1回ごとの乱流の時計は、フレームをまたいで同じ間隔で進む
	const Grid g = make_grid(r.setup);
	std::vector<double> clock;
	for (int i = 5; i < 8; i++)
		for (int step = 0; step < make_stepping(r.setup, r.at(i)).substeps; step++) clock.push_back(make_motion(r.setup, g, r.at(i), i, step).time);
	bool even = clock.size() == 6;	// 速さが半分なので、1フレームを4回でなく2回に分ける
	for (size_t i = 1; i < clock.size(); i++) even = even && std::abs(clock[i] - clock[i - 1] - time * 0.5) < 1e-6;
	CHECK(even);

	// 効かない値は、初期値にそろえる。変えても計算し直さない
	FrameParams p;
	p.turbulence = p.wind = p.buoyancy = 0.0;
	p.turb_size = 10.0, p.turb_seed = 5.0, p.wind_direction = 40.0, p.up = 0.0, p.turb_inside = false;
	settle(p, false);
	FrameParams plain;
	plain.turbulence = plain.wind = plain.buoyancy = 0.0;
	CHECK(p == plain);
	p.forces[1] = { ForceKind::Push, 10.0f, 20.0f, 30.0f, 0.0f, 40.0f, 0.1f };
	settle(p, false);
	CHECK(p == plain);
	p.forces[1] = { ForceKind::Push, 10.0f, 20.0f, 30.0f, 1.0f, 40.0f, 0.1f };
	settle(p, false);
	CHECK(p.forces[1].x == 10.0f && p.forces[1].direction == 0.0f);

	// 風の変わった分
	Record w;
	w.frames.resize(3);
	w.frames[1].wind = w.frames[2].wind = 100.0;
	w.frames[2].wind_direction = 90.0;
	w.link_motion();
	CHECK(w.frames[0].gust_x == 0.0 && w.frames[1].gust_x == 100.0 && std::abs(w.frames[2].gust_x + 100.0) < 1e-3 && std::abs(w.frames[2].gust_y - 100.0) < 1e-3);
	CHECK(make_motion(w.setup, g, w.at(1), 1, 0).gust_x == 100.0f && make_motion(w.setup, g, w.at(1), 1, 1).gust_x == 0.0f);

	// 速いほど細かく分け、遅ければ粗くする。決めた数なら、そのまま
	SimSetup setup;
	setup.rate = 30;
	FrameParams f;
	const auto steps = [&](double speed) {
		f.speed = speed;
		return make_stepping(setup, f).substeps;
	};
	CHECK(steps(1.0) == 4 && steps(4.0) == 16 && steps(0.5) == 2 && steps(0.01) == 1 && steps(0.0) == 1);
	f.sources[0].dx = 1e9f;
	CHECK(steps(1.0) == 8 && steps(0.25) == 8 && steps(4.0) == 32);
	setup.substeps = 3;
	CHECK(steps(4.0) == 3 && std::abs(make_stepping(setup, f).dt - 4.0 / 90.0) < 1e-12);
}

// 広げるときに混ぜる割合
void test_blur() {
	using namespace f2d;
	for (const double spread : { 1e-6, 0.01, 0.5, 4.0, 60.0, 300.0 }) {
		const Blur b = make_blur(spread * 0.5, 1.0, 1.0, false);
		double sum = b.weights[0], wide = 0.0;
		bool falling = true;
		for (int n = 1; n <= b.radius; n++) {
			const double w = b.weights[static_cast<size_t>(n)];
			sum += 2.0 * w;
			wide += 2.0 * w * n * n;
			falling = falling && w >= 0.0 && w <= b.weights[static_cast<size_t>(n) - 1];
		}
		CHECK(std::abs(sum - 1.0) < 1e-5 && std::abs(wide - spread) < spread * 0.01 + 2e-5 && falling && b.way_x == 1 && b.way_y == 0);
	}
	// とても強くても、足りる分だけにする
	const Blur most = make_blur(1e9, 1.0, 0.5, true);
	CHECK(most.radius == Blur::kMost && most.way_y == 1 && std::isfinite(most.weights[0]) && most.weights[0] > 0.0f);
}

void test_half() {
	using f2d::half_to_float;
	CHECK(half_to_float(0x0000) == 0.0f);
	CHECK(half_to_float(0x3c00) == 1.0f);
	CHECK(half_to_float(0xc400) == -4.0f);
	CHECK(half_to_float(0x7bff) == 65504.0f);
	CHECK(half_to_float(0x0001) == 1.0f / 16777216.0f);
	CHECK(half_to_float(0x7c00) > 1e30f);
	using f2d::float_to_half;
	bool same = true;
	for (uint16_t h = 0x0400; h <= 0x3c00; h++) same = same && float_to_half(half_to_float(h)) == h;
	CHECK(same && float_to_half(0.0f) == 0 && float_to_half(-1.0f) == 0 && float_to_half(5.0f) == 0x3c00);
}

void test_record() {
	using namespace f2d;
	Record a;
	CHECK(first_change(a, a) == kNoChange);
	Record b = a;
	b.setup.preroll = 2.0;
	CHECK(first_change(a, b) == 0);
	// 後ろに同じ値が続くだけなら、長さが違っても同じ
	b = a;
	b.frames.resize(100);
	CHECK(first_change(a, b) == kNoChange);
	b.shorten();
	CHECK(b.frames.size() == 1);
	b.frames.resize(100);
	b.frames[40].sources[0].x = 5.0;
	CHECK(first_change(a, b) == 40 && first_change(b, a) == 40);
	b.shorten();
	CHECK(b.frames.size() == 42 && b.at(40).sources[0].x == 5.0 && b.at(1000).sources[0].x == 0.0 && b.at(-30) == b.frames[0]);
	b.frames[0].fade = 1.0;
	CHECK(first_change(a, b) == 0);
}

// 計算の代わりに、元のフレームに1を足すだけの物で、棚の選び方を確かめる
struct FakeState {
	int frame = -1000, version = 0;	 // version：どの設定で計算したか
	bool made = false;
};
class FakeSimulation {
public:
	f2d::Checkpoints<FakeState> shelf;
	int computed = 0, version = 0;
	int changed_from = 0;  // このフレームから後ろは、今の version で計算した物のはず
	int room = 1000;	   // VRAMに作れる数

	FakeState take(int target, std::optional<int> in_use) {
		FakeState s = shelf.take_vram(target, in_use);
		if (!s.made && room == 0) {
			CHECK(shelf.shrink_vram());
			s = shelf.take_vram(target, in_use);
			CHECK(s.made);
		}
		if (!s.made) room--;
		s.made = true;
		return s;
	}
	void change(int frame) {
		shelf.drop_from(frame);
		version++;
		changed_from = frame;
	}
	void seek(int target) {
		const auto nearest = shelf.nearest(target);
		int at = nearest.value_or(-60);
		if (!shelf.vram().count(at)) {
			FakeState s = take(target, std::nullopt);
			s.frame = at;
			s.version = nearest ? shelf.memory().at(at).version : version;
			shelf.put_vram(at, std::move(s));
		}
		while (at < target) {
			FakeState s = take(target, at);
			CHECK(shelf.vram().at(at).frame == at);	 // 使っている物は捨てられていない
			s.frame = ++at;
			s.version = version;
			shelf.put_vram(at, std::move(s));
			if (shelf.wants_memory(at)) {
				shelf.take_memory();
				shelf.put_memory(at, FakeState{ shelf.vram().at(at) });
			}
			computed++;
		}
		const FakeState& s = shelf.vram().at(target);
		CHECK(s.frame == target && (target < changed_from || s.version == version));
	}
	int count(int target) {	 // 計算した数
		const int before = computed;
		seek(target);
		return computed - before;
	}
};

void test_checkpoints() {
	// 1920×1080 の初期値と同じくらいの数
	FakeSimulation a;
	a.shelf.set_limits(0, 39, 158);
	CHECK(a.count(600) == 660);
	CHECK(a.shelf.vram().size() == 39 && a.shelf.memory().size() == 21);
	int most = 0, total = 0;
	for (int f = 599; f >= 0; f--) {
		const int n = a.count(f);
		most = std::max(most, n);
		total += n;
	}
	std::printf("600フレームの逆再生：計算し直し 合計 %d、1回の最大 %d\n", total, most);
	CHECK(most <= 29 && total <= 600);	// 1区間に1回だけ
	CHECK(a.count(455) == 5 && a.count(456) == 1 && a.count(455) == 0);
	// 途中から変えたら、前の控えは残る
	a.change(300);
	CHECK(a.count(290) == 20 && a.count(310) == 20);
	CHECK(a.shelf.nearest(1000) == 455 || a.shelf.nearest(1000) == 310);
	a.change(-1000);
	CHECK(!a.shelf.nearest(1000) && a.shelf.memory().empty());

	// 長い尺：メモリがいっぱいになるたびに、間隔が2倍になる
	FakeSimulation b;
	b.shelf.set_limits(0, 10, 20);
	b.seek(36000);
	CHECK(b.shelf.memory().size() <= 20 && b.shelf.memory().count(0) && b.shelf.interval() == 1920);
	CHECK(b.count(20000) <= 1920);
	// 途中から変えると、空いた分だけまた細かく残す
	b.change(20000);
	CHECK(b.shelf.interval() == 30);
	b.seek(20100);
	CHECK(b.shelf.memory().count(20010) && b.shelf.memory().count(19200));

	// メモリを使わないとき：VRAMの半分までを控えに使う
	FakeSimulation c;
	c.shelf.set_limits(0, 40, 0);
	c.seek(3000);
	CHECK(c.shelf.memory().empty() && c.shelf.vram().size() == 40 && c.shelf.vram().count(0) && c.shelf.interval() == 240);
	CHECK(c.count(1500) <= 240);

	// 上限を減らすと、すぐに収まる。計算はできるまま
	a.seek(600);
	a.shelf.set_limits(10, 3, 5);
	CHECK(a.shelf.vram().size() <= 3 && a.shelf.memory().size() <= 5);
	a.seek(300);
	a.seek(100);
	a.shelf.set_limits(10, 0, 1);	// 少なすぎるときは、VRAM2つだけ
	CHECK(a.shelf.vram().size() <= 2 && a.shelf.memory().empty());
	a.seek(50);

	// VRAMに作れなくなっても、ある分だけで続ける
	FakeSimulation d;
	d.room = 5;
	d.shelf.set_limits(0, 39, 158);
	d.seek(200);
	CHECK(d.shelf.vram().size() == 5);

	// でたらめに動かして、変えて、上限を変えても、いつも正しい状態が出る（FakeSimulation の中で見ている）
	std::mt19937 random(7);
	FakeSimulation e;
	for (int i = 0; i < 3000; i++) {
		const auto pick = [&random](int n) { return static_cast<int>(random() % static_cast<unsigned>(n)); };
		if (i % 100 == 0) e.shelf.set_limits(pick(40), static_cast<size_t>(pick(30)), static_cast<size_t>(pick(30)));
		if (pick(20) == 0) e.change(pick(400));
		e.seek(pick(400));
	}
	CHECK(e.shelf.vram().size() <= 30);
}

// 複数の流体で、使ってよい量を分け合う
void test_share() {
	using f2d::Holder;
	using f2d::share_out;
	// 1つだけなら、設定の上限か、全体の上限
	CHECK(share_out(10.0, 3.0, {}).limit == 3.0 && share_out(2.0, 3.0, {}).limit == 2.0);
	// 描かれている物どうしは同じ量ずつ。描かれている物は空にしない
	const std::vector<Holder> active = { { 5.0, 9, true }, { 5.0, 9, true } };
	auto s = share_out(9.0, 5.0, active);
	CHECK(s.limit == 3.0 && s.empty.empty());
	// 描かれていない物は、足りないときだけ、古い順に空にする
	const std::vector<Holder> old = { { 4.0, 3, false }, { 4.0, 1, false }, { 0.0, 0, false }, { 4.0, 2, false }, { 2.0, 9, true } };
	s = share_out(20.0, 4.0, old);
	CHECK(s.limit == 4.0 && s.empty.empty());
	s = share_out(12.0, 4.0, old);
	CHECK(s.limit == 4.0 && s.empty == std::vector<size_t>({ 1, 3 }));
	s = share_out(0.0, 4.0, old);
	CHECK(s.limit == 0.0 && s.empty == std::vector<size_t>({ 1, 3, 0 }));

	// 空きが少し動いても、上限は動かない。減ったときは、必ず半分より下にする
	f2d::SteadyLimit limit;
	const double first = limit.update(100.0);
	CHECK(first <= 50.0 && first >= 40.0);
	CHECK(limit.update(95.0) == first && limit.update(110.0) == first);
	CHECK(limit.update(60.0) <= 30.0 && limit.update(100.0) == first);
	const double infinity = std::numeric_limits<double>::infinity();
	f2d::SteadyLimit unknown;  // 空きが分からないとき
	CHECK(unknown.update(infinity) == infinity && unknown.update(infinity) == infinity && share_out(infinity, 3.0, old).limit == 3.0);
}

// 「流体化」の絵の置き方と、フレームどうしのつながり
void test_sheet() {
	using namespace f2d;
	const auto close = [](double a, double b) { return std::abs(a - b) < 1e-6; };
	// 絵の (10, 0) は、2倍にして90度回すと、真ん中から下へ20
	const Affine a = placed({ 30.0f, -5.0f, 2.0f, 3.0f, 90.0f }, 1920, 1080);
	CHECK(close(a.xx * 10.0 + a.dx, 990.0) && close(a.yx * 10.0 + a.dy, 555.0));
	CHECK(close(a.xy * 10.0 + a.dx, 960.0) && close(a.yy * 10.0 + a.dy, 535.0));
	const Affine one = a * a.inverse();
	CHECK(close(one.xx, 1.0) && close(one.xy, 0.0) && close(one.dx, 0.0) && close(one.yx, 0.0) && close(one.yy, 1.0) && close(one.dy, 0.0));
	const Affine flat = placed({ 0.0f, 0.0f, 0.0f, 1.0f, 0.0f }, 1920, 1080).inverse();	 // 拡大率0でも割れる
	CHECK(std::isfinite(flat.xx) && std::isfinite(flat.dx));

	Record r;
	r.setup.map = true;
	r.setup.rate = 30;
	r.setup.begin = 3;
	r.frames[0].sheet.melt = 1.0f;
	r.frames.resize(6, r.frames[0]);
	const float xs[6] = { 0, 10, 20, 500, 500, 510 };  // 3で飛び移る
	for (size_t i = 0; i < 6; i++) r.frames[i].sheet.pose.x = xs[i];
	r.link_motion();
	CHECK(r.frames[0].sheet.from == r.frames[0].sheet.pose && !r.frames[0].sheet.leap);
	CHECK(r.frames[2].sheet.from.x == 10.0f && !r.frames[2].sheet.leap);
	CHECK(r.frames[3].sheet.from.x == 20.0f && r.frames[3].sheet.leap && !r.frames[4].sheet.leap);
	CHECK(make_stepping(r.setup).preroll == -3);  // 始まりから3フレームは、計算しない

	// 1フレームの中の動きを足すと、フレームの動きになる
	const int steps = make_stepping(r.setup, r.frames[2]).substeps;
	double sum = 0.0;
	for (int i = 0; i < steps; i++) {
		const Sheet s = make_sheet(r.setup, r.frames[2], 2, i, { 50.0f, 20.0f });
		CHECK(s.flags == Sheet::kMoving && std::abs(s.carry[0][2] + s.carry_back[0][2]) < 1e-5f);
		sum += s.carry[0][2];
	}
	CHECK(std::abs(sum - 10.0) < 1e-4);
	// 飛び移るときは、最初の1回で全部移る
	const Sheet first = make_sheet(r.setup, r.frames[3], 3, 0, { 50.0f, 20.0f }), second = make_sheet(r.setup, r.frames[3], 3, 1, { 50.0f, 20.0f });
	CHECK(first.flags == (Sheet::kMoving | Sheet::kLeap) && std::abs(first.carry[0][2] - 480.0f) < 1e-3f && second.flags == 0);
	// 溶けて落ちる向きは、「上の向き」の反対
	CHECK(close(first.way_x, 0.0) && close(first.way_y, 1.0));
	// 溶かしていなければ「上の向き」は結果に効かないので、そろえる。溶かしていれば残す
	FrameParams melting;
	melting.buoyancy = 0.0;
	melting.up = 30.0;
	melting.sheet.melt = 1.0f;
	FrameParams plain = melting;
	plain.sheet.melt = 0.0f;
	settle(melting, false);
	settle(plain, false);
	CHECK(melting.up == 30.0 && plain.up == FrameParams{}.up);
	// しずくの模様にも使うシードは、乱れがなくても、溶かしていれば残す
	for (FrameParams* const p : { &melting, &plain }) {
		p->turbulence = 0.0;
		p->turb_seed = 5.0;
		settle(*p, false);
	}
	CHECK(melting.turb_seed == 5.0 && plain.turb_seed == 0.0);

	// 「絵のまわり」の範囲は、絵と余白が入る64の倍数。出す絵は、元の絵と偶数・奇数をそろえる
	CHECK(area_around(100, 0) == 128 && area_around(112, 200) == 512 && area_around(113, 200) == 576 && area_around(4000, 9000) == 16320);
	CHECK(output_around(100, 512) == 512 && output_around(101, 512) == 511);

	// 「絵を出し続ける」：始まる前は計算しない。発生源は、絵と同じ置き方
	r.setup.map = false;
	r.setup.dye = true;
	CHECK(make_stepping(r.setup).preroll == -3);
	const SourceParams source = sheet_source({ 30.0f, -5.0f, 2.0f, -3.0f, 90.0f });
	CHECK(source.kind == SourceKind::Layer && source.channel == Channel::Color && source.heat == 0.0f && source.x == 30.0f && source.y == -5.0f && source.width == 2.0f && source.height == -3.0f && source.angle == 90.0f);
}

} // namespace

int main() {
	test_sheet();
	test_record();
	test_share();
	test_checkpoints();
	test_alias();
	test_placement();
	test_past();
	test_log_values();
	test_grid();
	test_borders();
	test_emits();
	test_motion();
	test_obstacles();
	test_stepping();
	test_clocks();
	test_blur();
	test_half();
	std::printf("%d 件成功、%d 件失敗\n", g_passed, g_failed);
	return g_failed == 0 ? 0 : 1;
}

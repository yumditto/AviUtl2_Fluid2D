// core の単体テスト
#include <cmath>
#include <cstdio>
#include <string>

#include "core/alias.h"
#include "core/grid.h"
#include "core/half.h"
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

void test_stepping() {
	using namespace f2d;
	const auto substeps = [](int rate, int scale) {
		SimParams p;
		p.rate = rate;
		p.scale = scale;
		return make_stepping(p).substeps;
	};
	CHECK(substeps(60, 1) == 1 && substeps(60000, 1001) == 1 && substeps(120, 1) == 1);
	CHECK(substeps(30, 1) == 2 && substeps(30000, 1001) == 2 && substeps(24, 1) == 3 && substeps(10, 1) == 6);
	SimParams p;
	p.rate = 30;
	p.substeps = 4;
	p.preroll = 1.5;
	const Stepping s = make_stepping(p);
	CHECK(s.substeps == 4 && s.preroll == 45 && s.dt == 1.0 / 30.0 / 4.0);
	CHECK(keep_ratio(0.0, 1.0) == 1.0);
	CHECK(std::abs(keep_ratio(2.0, 2.0) - 0.01) < 1e-12 && std::abs(keep_ratio(2.0, 1.0) - 0.1) < 1e-12);
}

void test_half() {
	using f2d::half_to_float;
	CHECK(half_to_float(0x0000) == 0.0f);
	CHECK(half_to_float(0x3c00) == 1.0f);
	CHECK(half_to_float(0xc400) == -4.0f);
	CHECK(half_to_float(0x7bff) == 65504.0f);
	CHECK(half_to_float(0x0001) == 1.0f / 16777216.0f);
	CHECK(half_to_float(0x7c00) > 1e30f);
}

} // namespace

int main() {
	test_alias();
	test_log_values();
	test_grid();
	test_stepping();
	test_half();
	std::printf("%d 件成功、%d 件失敗\n", g_passed, g_failed);
	return g_failed == 0 ? 0 : 1;
}

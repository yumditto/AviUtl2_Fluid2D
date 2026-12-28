// core の単体テスト
#include <cstdio>
#include <string>

#include "core/alias.h"
#include "core/frame_order.h"
#include "core/half.h"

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

void test_frame_order() {
	f2d::FrameOrder o;
	for (int f : { 0, 1, 2, 5, 6, 6, 3, 4 }) o.add(f, f < 5 ? 1u : 2u);
	CHECK(o.calls == 8 && o.next == 4 && o.skip == 1 && o.same == 1 && o.back == 1);
	CHECK(o.threads.size() == 2);
	CHECK(o.runs(10) == "0-2, 5-6, 6, 3-4");
	CHECK(o.runs(2) == "0-2, 5-6, ...");
	CHECK(f2d::FrameOrder().runs(3).empty());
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
	test_frame_order();
	test_half();
	std::printf("%d 件成功、%d 件失敗\n", g_passed, g_failed);
	return g_failed == 0 ? 0 : 1;
}

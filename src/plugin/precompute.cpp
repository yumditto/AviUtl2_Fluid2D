#include "precompute.h"

#include <algorithm>
#include <chrono>
#include <mutex>

#include "host.h"
#include "log.h"
#include "message_window.h"
#include "redraw.h"

namespace f2d::precompute {

namespace {

constexpr wchar_t kClass[] = L"Fluid2DPrecompute";
constexpr UINT kTick = 15;		// 次のフレームを頼みに行く間隔（ミリ秒）
constexpr int kInFlight = 8;	// いちどに頼んでおくフレームの数。多いと、やめるまでが遅れる
constexpr int kMostRefused = 200;	 // 続けてこの回数断られたら、やめる

using Clock = std::chrono::steady_clock;

struct Job {
	int64_t effect = 0;	 // 0なら、していない
	int number = 0;		 // 何回目の事前計算か。やめたあとに届いた知らせを見分ける
	int first = 0, total = 0;		 // シーンのフレーム番号で、始まりと数
	int asked = 0, finished = 0;	 // 頼んだ数と、終わった数
	int drawn = 0;					 // そのうち「流体」が描かれた数
	int refused = 0;
	Clock::time_point begin;
};
std::mutex g_mutex;	 // g_job を守る。持ったまま本体の関数を呼ばない
Job g_job;
HWND g_window = nullptr;

void on_rendered(void* param, int, const void*, int, int, int) {
	const std::lock_guard lock(g_mutex);
	if (g_job.effect && g_job.number == static_cast<int>(reinterpret_cast<intptr_t>(param))) g_job.finished++;
}

// 終える。窓の時計も止める
Job finish() {
	KillTimer(g_window, 1);
	const std::lock_guard lock(g_mutex);
	const Job job = g_job;
	g_job.effect = 0;
	return job;
}

void tick() {
	Job job;
	{
		const std::lock_guard lock(g_mutex);
		job = g_job;
	}
	if (!job.effect) return;
	if (job.finished >= job.total) {
		finish();
		const double seconds = std::chrono::duration<double>(Clock::now() - job.begin).count();
		log::info(L"事前計算が終わった：%d フレーム、%.1f 秒", job.total, seconds);
		if (job.drawn < job.total) log::warn(L"事前計算の間に描かれなかったフレームが %d ある（途中でシーンを替えたときなど）。もう一度押してください", job.total - job.drawn);
		redraw::ask();
		return;
	}
	// 書き出しと再生の間は待つ
	if (host().edit_state() != EDIT_HANDLE::EDIT_STATE_EDIT) return;
	while (job.asked < job.total && job.asked - job.finished < kInFlight) {
		{
			const std::lock_guard lock(g_mutex);
			g_job.asked++;	// 頼むとすぐに描かれることもあるので、先に数える
		}
		if (host().edit->rendering_scene_video(job.first + job.asked, reinterpret_cast<void*>(static_cast<intptr_t>(job.number)), on_rendered)) {
			job.asked++;
			const std::lock_guard lock(g_mutex);
			g_job.refused = 0;
			continue;
		}
		{
			const std::lock_guard lock(g_mutex);
			g_job.asked--;
			g_job.refused++;
		}
		if (job.refused + 1 < kMostRefused) return;
		finish();
		log::warn(L"事前計算を止めた：本体に描くのを断られた（%d / %d フレーム）", job.finished, job.total);
		redraw::ask();
		return;
	}
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
	if (message != WM_TIMER) return DefWindowProcW(window, message, wparam, lparam);
	tick();
	return 0;
}

} // namespace

void start() {
	if (!g_window) g_window = create_message_window(kClass, window_proc);
}

void stop() {
	if (!g_window) return;
	finish();
	destroy_message_window(g_window, kClass);
	g_window = nullptr;
}

void toggle(EDIT_SECTION& edit, OBJECT_HANDLE object, int64_t effect_id) {
	EDIT_HANDLE* const handle = host().edit;
	if (!g_window || !handle || !handle->rendering_scene_video) return log::error(L"事前計算を始められない");
	const Job before = finish();
	if (before.effect) {
		log::info(L"事前計算をやめた：%d / %d フレーム", before.finished, before.total);
		redraw::ask();
		if (before.effect == effect_id) return;
	}
	const OBJECT_LAYER_FRAME at = edit.get_object_layer_frame(object);
	const std::lock_guard lock(g_mutex);
	g_job = { effect_id, before.number + 1, at.start, std::max(at.end - at.start + 1, 1), 0, 0, 0, 0, Clock::now() };
	SetTimer(g_window, 1, kTick, nullptr);
	log::info(L"事前計算を始めた：%d フレーム", g_job.total);
}

Status status(int64_t effect_id, int frame) {
	const std::lock_guard lock(g_mutex);
	if (!g_job.effect || g_job.effect != effect_id) return {};
	const bool asked = frame >= g_job.finished && frame < g_job.asked;
	if (asked) g_job.drawn = std::max(g_job.drawn, frame + 1);
	return { true, g_job.finished, g_job.total, asked };
}

} // namespace f2d::precompute

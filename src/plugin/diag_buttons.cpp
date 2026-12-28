// 診断のボタン：まとめて調べる、順に描かせる（#7）、描き直しを頼む（#11）
#include <algorithm>
#include <atomic>
#include <chrono>
#include <mutex>
#include <string>

#include "core/frame_order.h"
#include "diag.h"
#include "host.h"
#include "items.h"
#include "log.h"

namespace f2d::diag {

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

std::atomic<bool> g_run_requested{ false };

// 見えない項目の番号を1つ足す。設定が変わるので、本体が描き直す見込み（Element3D で使っている方法）
bool touch(EDIT_SECTION* edit, EFFECT_HANDLE effect) {
	if (!edit || !effect || !edit->get_effect_data_value || !edit->set_effect_data_value) return false;
	ui::DiagData data;
	if (edit->get_effect_data_value(effect, ui::kDiagDataName, nullptr, 0) == static_cast<int>(sizeof(data)))
		edit->get_effect_data_value(effect, ui::kDiagDataName, &data, sizeof(data));
	data.revision++;
	return edit->set_effect_data_value(effect, ui::kDiagDataName, &data, sizeof(data));
}

//----------------------------------------------------------------------
// 順に描かせる（#7）

struct Batch {
	std::mutex mutex;
	bool active = false;
	bool asked = false;	 // 全部頼み終わった
	int accepted = 0, finished = 0, empty = 0;
	int first_frame = 0, last_frame = 0;
	FrameOrder drawn, called_back;
	int width = 0, height = 0;
	Clock::time_point start;
};
Batch g_batch;
constexpr int kBatchFrames = 60;

// 頼んだ分が全部終わっていたら、まとめをログに出す。mutex を持って呼ぶ
void finish_batch(Batch& b) {
	if (!b.active || !b.asked || b.finished < b.accepted) return;
	b.active = false;
	log::info(L"[診断 #7] 順に描かせる：頼んだ %d-%d（%d 回）→ 自分が描かれた %d 回（順番 %hs、スレッド %d 本）、完了の知らせ %d 回（順番 %hs、絵なし %d 回、大きさ %dx%d）、%.0f ms", b.first_frame,
			  b.last_frame, b.accepted, b.drawn.calls, b.drawn.runs(12).c_str(), static_cast<int>(b.drawn.threads.size()), b.finished,
			  b.called_back.runs(12).c_str(), b.empty, b.width, b.height, ms_since(b.start));
}

void on_rendered(void*, int frame, const void* buffer, int width, int height, int) {
	const std::lock_guard lock(g_batch.mutex);
	auto& b = g_batch;
	if (!b.active) return;
	b.finished++;
	b.called_back.add(frame, GetCurrentThreadId());
	if (!buffer) b.empty++;
	b.width = width;
	b.height = height;
	finish_batch(b);
}

//----------------------------------------------------------------------
// 描き直しを頼む（#11）。何も触らずに、方法を1つずつ試して、描かれたかを数える

constexpr UINT kStepMs = 1500;
constexpr wchar_t kWindowClass[] = L"Fluid2DDiagnostics";
constexpr const wchar_t* kMethodNames[] = {
	L"",
	L"A カーソルを同じ位置に置き直す",
	L"B 見えない項目の番号を変える",
	L"C 今のフレームの描画を頼む（rendering_scene_video）",
	L"D 設定項目に同じ値を書く",
	L"E カーソルを1つ隣へ動かして戻す",
};
constexpr int kMethods = static_cast<int>(std::size(kMethodNames)) - 1;

struct Redraw {
	HWND window = nullptr;
	int layer = 0, start = 0;  // 試すオブジェクトの場所（ハンドルは消えることがあるので、毎回探し直す）
	std::wstring effect;
	int method = 0;
	bool called = false;
	int draws_before = 0;
	Clock::time_point begin;
};
Redraw g_redraw;	 // メインスレッドだけで使う

void do_method(EDIT_SECTION* edit, int step) {
	auto& r = g_redraw;
	const OBJECT_HANDLE object = edit->find_object(r.layer, r.start);
	const EFFECT_HANDLE effect = object ? edit->find_effect(object, r.effect.c_str()) : nullptr;
	if (!effect) return;
	switch (r.method) {
	case 1:
		edit->set_cursor_layer_frame(edit->info->layer, edit->info->frame);
		r.called = true;
		break;
	case 2: r.called = touch(edit, effect); break;
	case 4:
		if (const char* v = edit->get_effect_item_value(effect, ui::kDiagTargetName)) {
			const std::string same = v;
			r.called = edit->set_effect_item_value(effect, ui::kDiagTargetName, same.c_str());
		}
		break;
	case 5: {
		const int move = edit->info->frame > 0 ? -1 : 1;
		edit->set_cursor_layer_frame(edit->info->layer, edit->info->frame + (step == 0 ? move : -move));
		r.called = true;
		break;
	}
	default: break;
	}
}

void start_method(int method) {
	auto& r = g_redraw;
	r.method = method;
	r.called = false;
	r.draws_before = g_fluid_draws;
	r.begin = Clock::now();
	g_redraw_method = method;  // 描かれたら、この方法の色になる
	EDIT_HANDLE* h = host().edit;
	if (method == 3) {
		EDIT_INFO info{};
		h->get_edit_info(&info, sizeof(info));
		r.called = h->rendering_scene_video(info.frame, nullptr, [](void*, int, const void*, int, int, int) {});
		return;
	}
	int step = 0;
	const int steps = method == 5 ? 2 : 1;
	for (; step < steps; step++)
		if (!h->call_edit_section_param(&step, [](void* p, EDIT_SECTION* edit) { do_method(edit, *static_cast<int*>(p)); })) break;
	if (step < steps) r.called = false;
}

void finish_method() {
	auto& r = g_redraw;
	const int draws = g_fluid_draws - r.draws_before;
	log::info(L"[診断 #11] %ls：頼めた=%ls、「流体」が描かれた回数 %d", kMethodNames[r.method], r.called ? L"はい" : L"いいえ", draws);
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
	if (message != WM_TIMER) return DefWindowProcW(window, message, wparam, lparam);
	auto& r = g_redraw;
	if (r.method > 0) finish_method();
	if (r.method < kMethods) {
		start_method(r.method + 1);
		return 0;
	}
	KillTimer(window, 1);
	r.method = 0;
	g_redraw_method = 0;
	log::info(L"[診断 #11] 終わり。画面に出た色（赤=A 緑=B 青=C 黄=D 紫=E）を教えてください。元の色に戻すには、カーソルを動かす");
	return 0;
}

bool ensure_window() {
	if (g_redraw.window) return true;
	HINSTANCE instance = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&window_proc), &instance);
	WNDCLASSW c{};
	c.lpfnWndProc = window_proc;
	c.hInstance = instance;
	c.lpszClassName = kWindowClass;
	RegisterClassW(&c);
	// 画面に出ない、知らせを受けるだけの窓
	g_redraw.window = CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
	return g_redraw.window != nullptr;
}

} // namespace

bool take_run_request() { return g_run_requested.exchange(false); }

void on_run_button(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	g_run_requested = true;
	const bool ok = edit && object && touch(edit, edit->find_effect(object, effect));
	log::info(L"[診断] 「調べる」：次に「流体」が描かれたときに調べる（%ls）。結果が出なければ、カーソルを動かす", ok ? L"描き直しを頼んだ" : L"描き直しを頼めなかった");
}

void on_render_order_button(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR, LPCWSTR) {
	EDIT_HANDLE* h = host().edit;
	if (!edit || !object || !h || !h->rendering_object_video) {
		log::info(L"[診断 #7] rendering_object_video が使えない");
		return;
	}
	const OBJECT_LAYER_FRAME place = edit->get_object_layer_frame(object);
	const int first = place.start, last = std::min(place.end, place.start + kBatchFrames - 1);
	auto& b = g_batch;
	{
		const std::lock_guard lock(b.mutex);
		if (b.active && ms_since(b.start) < 60000.0) {
			log::info(L"[診断 #7] 前に頼んだ分がまだ終わっていない（%d / %d）", b.finished, b.accepted);
			return;
		}
		b.active = true;
		b.asked = false;
		b.accepted = b.finished = b.empty = 0;
		b.drawn = b.called_back = FrameOrder{};
		b.first_frame = first;
		b.last_frame = last;
		b.start = Clock::now();
	}
	// 頼む間は mutex を持たない（描画や完了の知らせは別のスレッドから来る）
	int accepted = 0;
	for (int frame = first; frame <= last; frame++)
		if (h->rendering_object_video(object, frame, true, nullptr, on_rendered)) accepted++;
	log::info(L"[診断 #7] 自分のオブジェクトの %d-%d フレーム（シーンの番号）を頼んだ：受け付け %d / %d", first, last, accepted, last - first + 1);
	const std::lock_guard lock(b.mutex);
	b.accepted = accepted;
	b.asked = true;
	finish_batch(b);
}

void record_batch_draw(FILTER_PROC_VIDEO* video) {
	const std::lock_guard lock(g_batch.mutex);
	if (g_batch.active) g_batch.drawn.add(video->object->frame + video->object->frame_s, GetCurrentThreadId());
}

void on_redraw_button(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	auto& r = g_redraw;
	if (!edit || !object || !host().edit || !ensure_window()) {
		log::info(L"[診断 #11] 始められない");
		return;
	}
	if (r.method > 0) return;  // 試している途中
	const OBJECT_LAYER_FRAME place = edit->get_object_layer_frame(object);
	r.layer = place.layer;
	r.start = place.start;
	r.effect = effect ? effect : L"流体";
	log::info(L"[診断 #11] 描き直しの頼み方を %d つ試す。%d 秒ほど何も触らずに、画面の色を見ていてください", kMethods, static_cast<int>(kMethods * kStepMs / 1000) + 1);
	SetTimer(r.window, 1, kStepMs, nullptr);
}

void shutdown() {
	if (g_redraw.window) DestroyWindow(g_redraw.window);
	g_redraw.window = nullptr;
}

} // namespace f2d::diag

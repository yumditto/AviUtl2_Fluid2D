// 「まとめて調べる」：物を置く → 順に描かせながら記録する → 最後のフレームで過去の値と絵を調べる → 片付ける → 結果をコピーする
#include "diag_auto.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "diag.h"
#include "diag_rebuild.h"
#include "host.h"
#include "items.h"
#include "log.h"

namespace f2d::diag {

namespace {

//----------------------------------------------------------------------
// 結果をコピーするために、ログの行を覚えておく

struct Lines {
	std::mutex mutex;
	std::vector<std::wstring> list;
};
Lines g_lines;
// 起動したときの行と新しい行を残し、多すぎるときは間を捨てる
constexpr size_t kFirstLines = 200, kMaxLines = 800;

void keep_line(const wchar_t* line) {
	const std::lock_guard lock(g_lines.mutex);
	if (g_lines.list.size() >= kMaxLines) g_lines.list.erase(g_lines.list.begin() + static_cast<std::ptrdiff_t>(kFirstLines));
	g_lines.list.push_back(line);
}

bool copy_lines(HWND window) {
	std::wstring text;
	{
		const std::lock_guard lock(g_lines.mutex);
		for (const auto& line : g_lines.list) text += line + L"\r\n";
	}
	const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
	const HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
	if (!memory) return false;
	if (void* p = GlobalLock(memory)) {
		std::memcpy(p, text.c_str(), bytes);
		GlobalUnlock(memory);
	}
	bool ok = false;
	if (OpenClipboard(window)) {
		EmptyClipboard();
		ok = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
		CloseClipboard();
	}
	if (!ok) GlobalFree(memory);  // 渡せたときは、クリップボードの物になる
	return ok;
}

//----------------------------------------------------------------------
// 描画の側（別のスレッド）と受け渡しする物

struct Target {
	int layer = 0;
	std::wstring label;
	bool rebuild = true;  // 絵を記録して作り直す（false は位置だけ）
};
struct Record {
	bool has_pose = false;
	OBJECT_IMAGE_PARAM pose{};
	Thumb thumb;
};
struct Run {
	std::mutex mutex;
	bool active = false;
	int first = 0, last = 0;
	std::vector<Target> targets;
	std::map<int, std::map<int, Record>> records;  // レイヤー → シーンのフレーム
	int draws = 0;
	bool checked = false;
	std::set<int> serials;	 // 描いた入れ物（func_create ごとの番号）
};
Run g_run;

constexpr int kBack = 10;
constexpr double kSizeFrom = 100.0, kSizeTo = 300.0;	 // 図形のサイズの移動
constexpr LPCWSTR kSizeName = L"サイズ";
constexpr LPCWSTR kFigureLabel = L"図形";

double pose_difference(const OBJECT_IMAGE_PARAM& a, const OBJECT_IMAGE_PARAM& b) {
	const double d[] = { a.x - b.x, a.y - b.y, a.z - b.z, a.rx - b.rx, a.ry - b.ry, a.rz - b.rz, a.sx - b.sx, a.sy - b.sy, a.cx - b.cx, a.cy - b.cy, a.alpha - b.alpha };
	double most = 0.0;
	for (double v : d) most = std::max(most, std::abs(v));
	return most;
}

// トラックのフレーム番号の基準（#4）。移動の値が分かっている図形で決める
void check_base(EDIT_SECTION* edit, OBJECT_HANDLE figure) {
	const EFFECT_HANDLE effect = edit->get_effect_handle(figure, 0);
	const OBJECT_LAYER_FRAME place = edit->get_object_layer_frame(figure);
	double by_object = 0.0, by_scene = 0.0;
	if (!effect || !edit->get_effect_track_value(effect, kSizeName, kBack, &by_object) ||
		!edit->get_effect_track_value(effect, kSizeName, place.start + kBack, &by_scene)) {
		log::info(L"[診断 #4] 図形のサイズを読めない");
		return;
	}
	const double want = kSizeFrom + (kSizeTo - kSizeFrom) * kBack / std::max(place.end - place.start, 1);
	const double object_error = std::abs(by_object - want), scene_error = std::abs(by_scene - want);
	if (std::abs(object_error - scene_error) > 1.0) set_frame_base(object_error < scene_error ? FrameBase::Object : FrameBase::Scene);
	const FrameBase base = frame_base();
	log::info(L"[診断 #4] get_effect_track_value のフレーム番号：%ls（%d から始まる図形の %d フレーム目のサイズ：期待 %.2f、オブジェクト基準 %.2f、シーン基準 %.2f）",
			  base == FrameBase::Object	 ? L"オブジェクト基準"
			  : base == FrameBase::Scene ? L"シーン基準"
										 : L"決まらない",
			  place.start, kBack, want, by_object, by_scene);
}

// 過去の位置（#5・#6）。今から 30 フレーム前までを、描いたときの位置と比べる
void check_past_pose(FILTER_PROC_VIDEO* video, OBJECT_HANDLE handle, const Target& target, const std::map<int, Record>& records, int now) {
	const double frame_seconds = static_cast<double>(video->scene->scale) / std::max(video->scene->rate, 1);
	int compared = 0, matched = 0, unreadable = 0;
	double worst = 0.0, moved = 0.0;
	for (const auto& [frame, record] : records) {
		if (!record.has_pose || frame >= now || frame < now - 30) continue;
		OBJECT_IMAGE_PARAM p{};
		if (!video->get_output_image_param(handle, (frame - now) * frame_seconds, &p, sizeof(p))) {
			unreadable++;
			continue;
		}
		const double error = pose_difference(p, record.pose);
		compared++;
		matched += error < 0.06 ? 1 : 0;
		worst = std::max(worst, error);
		if (const auto current = records.find(now); current != records.end()) moved = std::max(moved, pose_difference(current->second.pose, record.pose));
	}
	log::info(L"[診断 #6] %lsの過去の位置（30 フレーム前まで）：一致 %d / %d、読めない %d、差の最大 %.2f（この間に最大 %.1f 動いた）", target.label.c_str(), matched, compared,
			  unreadable, worst, moved);
}

// もう終わったオブジェクトを、過去のオフセットで見つけて位置を読めるか（#6）
void check_ended(FILTER_PROC_VIDEO* video, const Target& target, const std::map<int, Record>& records, int now) {
	if (records.empty()) {
		log::info(L"[診断 #6] %lsを記録できなかった", target.label.c_str());
		return;
	}
	const auto middle = std::next(records.begin(), static_cast<std::ptrdiff_t>(records.size() / 2));
	const double offset = static_cast<double>((middle->first - now) * video->scene->scale) / std::max(video->scene->rate, 1);
	const OBJECT_HANDLE handle = video->get_image_object(target.layer, offset);
	OBJECT_IMAGE_PARAM p{};
	const bool read = handle && video->get_output_image_param(handle, offset, &p, sizeof(p));
	log::info(L"[診断 #6] %lsを %.2f 秒前で探す：%ls、位置を%ls（描いたときとの差 %.2f）", target.label.c_str(), -offset, handle ? L"見つかった" : L"見つからない", read ? L"読めた" : L"読めない",
			  read ? pose_difference(p, middle->second.pose) : 0.0);
}

const std::string* find_value(const Alias& alias, const char* key) {
	if (alias.effects.empty()) return nullptr;
	for (const auto& i : alias.effects[0].items)
		if (i.key == key) return &i.value;
	return nullptr;
}

// 過去の絵を作り直せるか（#8）
void check_rebuild(FILTER_PROC_VIDEO* video, OBJECT_HANDLE handle, const Target& target, const std::map<int, Record>& records, int now) {
	EDIT_SECTION* edit = video->edit;
	const char* text = edit->get_object_alias(handle);
	if (!text) {
		log::info(L"[診断 #8] %lsの設定の文字列を読めない", target.label.c_str());
		return;
	}
	const std::string copied = text;  // 次に文字列を返す関数を呼ぶと消えるので写す
	const Alias alias = parse_alias(copied);
	log_alias(alias);
	const int past = now - kBack;
	const auto then = records.find(past), current = records.find(now);
	if (then == records.end() || current == records.end()) {
		log::info(L"[診断 #8] %lsの絵の記録がない（%d 枚）", target.label.c_str(), static_cast<int>(records.size()));
		return;
	}
	const Thumb& past_image = then->second.thumb;
	const Thumb& now_image = current->second.thumb;
	auto attempt = [&](const wchar_t* how, int frame, const std::vector<AliasItem>& force) {
		const Rebuilt r = rebuild(video, handle, alias, frame, force);
		const float to_past = thumb_distance(r.thumb, past_image), to_now = thumb_distance(r.thumb, now_image);
		const bool is_past = to_past < 1.5f, is_now = to_now < 1.5f;
		log::info(L"[診断 #8] %ls：%ls → %ls（過去の絵との差 %.1f、今の絵との差 %.1f）入力=%ls、フィルタ効果 %d / %d、%.1f ms。置きかえた項目：%ls", target.label.c_str(), how,
				  is_past && is_now ? L"過去と今が同じ絵で、判定できない"
				  : is_past			? L"過去の絵になった"
				  : is_now			? L"今の絵のまま"
									: L"どちらでもない",
				  to_past, to_now, r.input ? L"できた" : L"できない", r.filters_ok, r.filters, r.ms, r.changed.empty() ? L"なし" : r.changed.c_str());
	};
	attempt(L"今の値で作る", now, {});
	attempt(L"10フレーム前の値で作る", past, {});

	// 動画ファイル：再生位置の渡し方を変えて試す
	const std::string* position = find_value(alias, "再生位置");
	const std::string* speed = find_value(alias, "再生速度");
	if (!position || !speed) return;
	const int start = edit->get_object_layer_frame(handle).start;
	const double fps = static_cast<double>(video->scene->rate) / std::max(video->scene->scale, 1);
	const double from = std::atof(position->c_str()), rate = std::atof(speed->c_str()) / 100.0;
	const auto seconds = [&](int frames) { return frames / fps * rate; };
	const double then_seconds = from + seconds(past - start);
	const auto text_of = [](double v) { return number_like(v, "0.000"); };
	attempt(L"再生位置に10フレーム前の秒を渡す", past, { { "再生位置", text_of(then_seconds) } });
	attempt(L"同じ秒と、再生速度0を渡す", past, { { "再生位置", text_of(then_seconds) }, { "再生速度", "0.00" } });
	// 渡した秒に、経った時間が足される場合
	attempt(L"相手の経過時間を引いて渡す", past, { { "再生位置", text_of(then_seconds - seconds(now - start)) } });
	attempt(L"「流体」の経過時間を引いて渡す", past, { { "再生位置", text_of(then_seconds - seconds(video->object->frame)) } });
	check_video_file(alias);
}

//----------------------------------------------------------------------
// ボタンの側（メインスレッドだけで使う）

constexpr UINT kTickMs = 400;
constexpr wchar_t kWindowClass[] = L"Fluid2DDiagnostics";

enum class Step { Idle, Ask, Wait, CleanUp, Redraw, Finish };
struct Created {
	int64_t id;
	int layer, start;
};
struct Controller {
	HWND window = nullptr;
	Step step = Step::Idle;
	std::vector<Created> created;
	int layer = 0, start = 0;	// 「流体」の場所（ハンドルは消えることがあるので、毎回探し直す）
	int accepted = 0;
	int retries = 0;
	bool by_object = false;	 // 自分のオブジェクトだけを描かせる方法に切りかえた
	int draws_before = 0, serial_before = 0;
	Clock::time_point begin;
};
Controller g_main;
std::atomic<int> g_rendered{ 0 };  // 描き終わった知らせの数
std::atomic<int> g_last_serial{ 0 };	// 最後に描いた「流体」の入れ物

void on_rendered(void*, int, const void*, int, int, int) { g_rendered++; }

// 本体のログで確かめた書き方（移動は「始め,終わり,直線移動,0」）
const char* const kFigureAlias =
	"[Object]\r\n[Object.0]\r\neffect.name=図形\r\n図形の種類=円\r\nサイズ=100,300,直線移動,0\r\n色=ff8000\r\n[Object.1]\r\neffect.name=標準描画\r\n"
	"X=-300.00,300.00,直線移動,0\r\n[Object.2]\r\neffect.name=ぼかし\r\n範囲=5\r\n";
const char* const kTextAlias = "[Object]\r\n[Object.0]\r\neffect.name=テキスト\r\nサイズ=60.00\r\n表示速度=10.00\r\nテキスト=あいうえおかきくけこさしすせそたちつてと\r\n"
							   "[Object.1]\r\neffect.name=標準描画\r\nY=200.00\r\n";

void place(EDIT_SECTION* edit, std::vector<Target>& targets, const char* alias, const wchar_t* label, int layer, int start, int end, bool rebuild) {
	const OBJECT_HANDLE h = edit->create_object_from_alias(alias, layer, start, end - start + 1);
	if (!h) {
		log::info(L"[診断] 確かめる%lsを置けなかった", label);
		return;
	}
	const OBJECT_LAYER_FRAME at = edit->get_object_layer_frame(h);
	g_main.created.push_back({ edit->get_object_id(h), at.layer, at.start });
	targets.push_back({ at.layer, label, rebuild });
}

// 自分が置いた物だけを消す。編集できないときは false
bool remove_created() {
	return host().edit->call_edit_section_param(nullptr, [](void*, EDIT_SECTION* edit) {
		for (const auto& c : g_main.created) {
			const OBJECT_HANDLE h = edit->find_object(c.layer, c.start);
			if (h && edit->get_object_id(h) == c.id) edit->delete_object(h);
			else log::info(L"[診断] 置いた物が見つからない（レイヤー%d）。残っていたら消してください", c.layer + 1);
		}
		g_main.created.clear();
	});
}

void ask_frames() {
	EDIT_HANDLE* h = host().edit;
	g_rendered = 0;
	g_main.accepted = 0;
	int first = 0, last = 0;
	{
		const std::lock_guard lock(g_run.mutex);
		first = g_run.first;
		last = g_run.last;
	}
	if (!g_main.by_object) {
		for (int frame = first; frame <= last; frame++) g_main.accepted += h->rendering_scene_video(frame, nullptr, on_rendered) ? 1 : 0;
	} else {
		h->call_edit_section_param(nullptr, [](void*, EDIT_SECTION* edit) {
			const OBJECT_HANDLE self = edit->find_object(g_main.layer, g_main.start);
			for (int frame = g_run.first; self && frame <= g_run.last; frame++)	 // first と last は、始めたあと変わらない
				g_main.accepted += host().edit->rendering_object_video(self, frame, true, nullptr, on_rendered) ? 1 : 0;
		});
	}
	log::info(L"[診断 #7] %lsを、シーンのフレーム %d-%d で順に頼んだ：受け付け %d", g_main.by_object ? L"自分のオブジェクト" : L"シーン全体", first, last, g_main.accepted);
}

void tick() {
	auto& m = g_main;
	switch (m.step) {
	case Step::Idle: return;
	case Step::Ask:
		ask_frames();
		m.begin = Clock::now();
		m.step = Step::Wait;
		return;
	case Step::Wait: {
		const bool timeout = ms_since(m.begin) > 60000.0;
		if (g_rendered < m.accepted && !timeout) return;
		int draws = 0;
		bool checked = false;
		std::set<int> serials;
		{
			const std::lock_guard lock(g_run.mutex);
			draws = g_run.draws;
			checked = g_run.checked;
			serials = g_run.serials;
			if (!checked && !m.by_object) {	 // シーン全体では「流体」まで描かれなかった
				g_run.records.clear();
				g_run.draws = 0;
			} else {
				g_run.active = false;
			}
		}
		log::info(L"[診断 #7] 描き終わった知らせ %d、「流体」が描かれた回数 %d、%.0f ms%ls", g_rendered.load(), draws, ms_since(m.begin), timeout ? L"（時間切れ）" : L"");
		log::info(L"[診断 #16] 設定を変えたあとに使われた入れ物 %d 個、変える前の入れ物を%ls", static_cast<int>(serials.size()),
				  serials.count(m.serial_before) ? L"使い続けた" : L"使わなかった");
		if (!checked && !m.by_object) {
			m.by_object = true;
			m.step = Step::Ask;
			return;
		}
		if (!checked) log::info(L"[診断] 最後のフレームが描かれなかったので、過去の値と絵は調べられなかった");
		m.step = Step::CleanUp;
		return;
	}
	case Step::CleanUp:
		if (!m.created.empty() && !remove_created() && ++m.retries < 20) return;
		if (!m.created.empty()) log::info(L"[診断] 置いた物を片付けられなかった。一番下のレイヤーの図形と文字を消してください");
		m.step = Step::Redraw;
		return;
	case Step::Redraw:
		// 描き直しの頼み方（#11）：カーソルを同じ位置に置き直す。描かれた「流体」は緑になる
		m.draws_before = g_fluid_draws;
		g_show_done = true;
		host().edit->call_edit_section_param(nullptr, [](void*, EDIT_SECTION* edit) { edit->set_cursor_layer_frame(edit->info->layer, edit->info->frame); });
		m.step = Step::Finish;
		return;
	case Step::Finish:
		KillTimer(m.window, 1);
		m.step = Step::Idle;
		g_show_done = false;
		log::info(L"[診断 #11] カーソルを同じ位置に置き直す：「流体」が描かれた回数 %d", g_fluid_draws - m.draws_before);
		log::info(L"[診断] 「まとめて調べる」を終わる");
		if (copy_lines(m.window)) log::info(L"[診断] 結果をコピーしました。メモ帳などに貼り付けて送ってください");
		else log::info(L"[診断] コピーできませんでした。ログの [診断] の行を送ってください");
		return;
	}
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
	if (message != WM_TIMER) return DefWindowProcW(window, message, wparam, lparam);
	tick();
	return 0;
}

bool ensure_window() {
	if (g_main.window) return true;
	HINSTANCE instance = nullptr;
	GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&window_proc), &instance);
	WNDCLASSW c{};
	c.lpfnWndProc = window_proc;
	c.hInstance = instance;
	c.lpszClassName = kWindowClass;
	RegisterClassW(&c);
	// 画面に出ない、知らせを受けるだけの窓
	g_main.window = CreateWindowExW(0, kWindowClass, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
	return g_main.window != nullptr;
}

// 見えない項目の番号を1つ足す（設定が変わったときの動きを見る。#10・#16）
void touch(EDIT_SECTION* edit, EFFECT_HANDLE effect) {
	if (!effect) return;
	ui::DiagData data;
	if (edit->get_effect_data_value(effect, ui::kDiagDataName, nullptr, 0) == static_cast<int>(sizeof(data)))
		edit->get_effect_data_value(effect, ui::kDiagDataName, &data, sizeof(data));
	data.revision++;
	edit->set_effect_data_value(effect, ui::kDiagDataName, &data, sizeof(data));
}

} // namespace

void on_auto_button(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	auto& m = g_main;
	if (!edit || !object || !host().edit || !ensure_window()) {
		log::info(L"[診断] 「まとめて調べる」を始められない");
		return;
	}
	if (m.step != Step::Idle) return;  // 調べている途中
	const OBJECT_LAYER_FRAME self = edit->get_object_layer_frame(object);
	EDIT_INFO& info = *edit->info;
	const int second = std::max(info.rate / std::max(info.scale, 1), 1);
	const int length = std::max(second * 3 / 2, 45), short_length = std::max(second * 3 / 5, 12);
	if (self.end - self.start + 1 < length) {
		log::info(L"[診断] 「流体」を2秒以上の長さにしてから、もう一度押してください");
		return;
	}
	log::info(L"[診断] 「まとめて調べる」を始める（「流体」はフレーム %d-%d、%d/%d fps）", self.start, self.end, info.rate, info.scale);
	log_calls();
	m.layer = self.layer;
	m.start = self.start;
	m.retries = 0;
	m.serial_before = g_last_serial;
	m.by_object = false;
	m.created.clear();
	const int last = self.start + length - 1;
	// 空いているレイヤーに置く。0フレームから始まる「流体」でも基準が分かるように、5フレームずらす
	std::vector<Target> targets;
	const int layer = info.layer_max + 1, start = self.start + 5;
	place(edit, targets, kFigureAlias, kFigureLabel, layer, start, last, true);
	place(edit, targets, kTextAlias, L"1文字ずつ出る文字", layer + 1, start, last, true);
	place(edit, targets, kFigureAlias, L"先に終わる図形", layer + 2, start, start + short_length - 1, false);
	const int chosen = static_cast<int>(std::lround(ui::fluid_diag().target_layer->value)) - 1;	// 画面の番号は1から、関数の番号は0から
	if (chosen >= 0 && chosen != self.layer) targets.push_back({ chosen, L"相手のレイヤー", true });
	{
		const std::lock_guard lock(g_run.mutex);
		g_run.targets = std::move(targets);
		g_run.records.clear();
		g_run.serials.clear();
		g_run.draws = 0;
		g_run.checked = false;
		g_run.first = self.start;
		g_run.last = last;
		g_run.active = true;
	}
	touch(edit, edit->find_effect(object, effect ? effect : L"流体"));
	m.step = Step::Ask;
	SetTimer(m.window, 1, kTickMs, nullptr);
}

void auto_frame(FILTER_PROC_VIDEO* video, int serial) {
	const int frame = video->object->frame + video->object->frame_s;
	g_last_serial = serial;
	std::vector<Target> targets;
	bool last = false;
	{
		const std::lock_guard lock(g_run.mutex);
		if (!g_run.active || frame < g_run.first || frame > g_run.last) return;
		targets = g_run.targets;
		g_run.draws++;
		g_run.serials.insert(serial);
		last = frame == g_run.last && !g_run.checked;
		if (last) g_run.checked = true;
	}
	// 本体の関数を呼ぶ間は、mutex を持たない
	std::map<int, Record> seen;
	for (const auto& t : targets) {
		const OBJECT_HANDLE handle = video->get_image_object(t.layer, 0.0);
		if (!handle) continue;
		Record r;
		r.has_pose = video->get_output_image_param(handle, 0.0, &r.pose, sizeof(r.pose));
		if (t.rebuild) read_layer_thumb(video, t.layer, r.thumb);
		seen[t.layer] = r;
	}
	std::map<int, std::map<int, Record>> records;
	{
		const std::lock_guard lock(g_run.mutex);
		for (auto& [layer, r] : seen) g_run.records[layer][frame] = r;
		if (last) records = g_run.records;
	}
	if (!last) return;

	for (const auto& t : targets) {
		if (!t.rebuild) {
			check_ended(video, t, records[t.layer], frame);
			continue;
		}
		const OBJECT_HANDLE handle = video->get_image_object(t.layer, 0.0);
		if (!handle) {
			log::info(L"[診断] %lsが、最後のフレームで見つからない", t.label.c_str());
			continue;
		}
		if (t.label == kFigureLabel) check_base(video->edit, handle);
		check_past_pose(video, handle, t, records[t.layer], frame);
		check_rebuild(video, handle, t, records[t.layer], frame);
	}
}

void start_auto() { log::set_tap(keep_line); }

void shutdown() {
	log::set_tap(nullptr);
	if (g_main.window) DestroyWindow(g_main.window);
	g_main.window = nullptr;
}

} // namespace f2d::diag

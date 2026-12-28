#include "diag.h"

#include <d3d11_4.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <mutex>
#include <tuple>

#include "core/alias.h"
#include "core/frame_order.h"
#include "f2d_version.h"
#include "host.h"
#include "items.h"
#include "log.h"
#include "sim/state_check.h"

namespace f2d::diag {

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

const wchar_t* effect_label(Effect e) { return e == Effect::Fluid ? L"流体" : L"流体化"; }
const wchar_t* state_label(int state) {
	switch (state) {
	case EDIT_HANDLE::EDIT_STATE_EDIT: return L"編集中";
	case EDIT_HANDLE::EDIT_STATE_PLAY: return L"再生中";
	case EDIT_HANDLE::EDIT_STATE_SAVE: return L"書き出し中";
	default: return L"不明";
	}
}

std::atomic<FrameBase> g_frame_base{ FrameBase::Unknown };

//----------------------------------------------------------------------
// 呼ばれ方の記録（#3・#12・#13）

struct Calls {
	std::mutex mutex;
	int state = -1;	 // 今の区間の編集状態
	int inside = 0, most_inside = 0;
	std::map<std::tuple<int, int64_t, int64_t, int>, FrameOrder> orders;  // 効果の種類、エフェクト、オブジェクト、個別の番号
	int references = 0;	 // 参照フレームをログに出した数
	int last_normal = -1;
	std::wstring scene;	 // 最後にログへ出した画面の大きさ
	int scene_logs = 0;
};
Calls g_calls;

// 編集状態が変わっていたら、今までの区間のまとめを出す。mutex を持って呼ぶ
void flush_calls(int state) {
	if (state == g_calls.state) return;
	const int before = g_calls.state;
	g_calls.state = state;
	if (before == EDIT_HANDLE::EDIT_STATE_PLAY || before == EDIT_HANDLE::EDIT_STATE_SAVE) {
		int n = 0;
		for (const auto& [key, order] : g_calls.orders) {
			if (n++ >= 6) break;
			log::info(L"[診断 #3] %ls：%ls（エフェクト=%lld オブジェクト=%lld 個別=%d）描画 %d 回：1つ先=%d 同じ=%d 飛び=%d 戻り=%d、スレッド %d 本、順番 %hs",
					  state_label(before), effect_label(static_cast<Effect>(std::get<0>(key))), static_cast<long long>(std::get<1>(key)),
					  static_cast<long long>(std::get<2>(key)), std::get<3>(key), order.calls, order.next, order.same, order.skip, order.back,
					  static_cast<int>(order.threads.size()), order.runs(20).c_str());
		}
		if (n) log::info(L"[診断 #3] %ls：同時に呼ばれた数の最大 %d", state_label(before), g_calls.most_inside);
	}
	g_calls.orders.clear();
	g_calls.most_inside = g_calls.inside;
}

void on_edit_state_event(void*) {
	const int state = host().edit_state();
	const std::lock_guard lock(g_calls.mutex);
	flush_calls(state);
}

//----------------------------------------------------------------------
// エフェクトの数（#16）

struct Lives {
	std::mutex mutex;
	int alive[2] = {}, logs = 0;
};
Lives g_lives;
constexpr int kLifeLogs = 120;

void log_life(Effect e, int64_t id, bool created) {
	const std::lock_guard lock(g_lives.mutex);
	int& alive = g_lives.alive[static_cast<int>(e)];
	alive += created ? 1 : -1;
	if (g_lives.logs >= kLifeLogs) return;
	log::info(L"[診断 #16] %ls %ls：エフェクトID=%lld（今ある数 %d）", effect_label(e), created ? L"func_create" : L"func_destroy",
			  static_cast<long long>(id), alive);
	if (++g_lives.logs == kLifeLogs) log::info(L"[診断 #16] 多いので、ここから先は出さない");
}

//----------------------------------------------------------------------

const wchar_t* format_name(DXGI_FORMAT f) {
	switch (f) {
	case DXGI_FORMAT_R16G16B16A16_FLOAT: return L"R16G16B16A16_FLOAT";
	case DXGI_FORMAT_R16G16B16A16_UNORM: return L"R16G16B16A16_UNORM";
	case DXGI_FORMAT_R8G8B8A8_UNORM: return L"R8G8B8A8_UNORM";
	case DXGI_FORMAT_B8G8R8A8_UNORM: return L"B8G8R8A8_UNORM";
	default: return L"その他";
	}
}

// この種類のログを初めて出すときだけ true
bool first(FluidState& s, const char* key) {
	if (std::find(s.done.begin(), s.done.end(), key) != s.done.end()) return false;
	s.done.push_back(key);
	return true;
}

void log_start(ID3D11Texture2D* image) {
	log::info(L"[診断] version %ls。本体の番号 %lu（#17）。設定項目：流体 %d 個（値を持つ項目 %d）、流体化 %d 個（値を持つ項目 %d）（#18）", F2D_VERSION_STRING,
			  static_cast<unsigned long>(host().version), ui::fluid_set().count, static_cast<int>(ui::fluid_set().infos.size()), ui::fluidize_set().count,
			  static_cast<int>(ui::fluidize_set().infos.size()));
	if (!image) return;
	sim::ComPtr<ID3D11Device> device;
	image->GetDevice(&device);
	sim::ComPtr<IDXGIDevice> dxgi;
	sim::ComPtr<IDXGIAdapter> adapter;
	if (SUCCEEDED(device.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter))) {
		DXGI_ADAPTER_DESC d{};
		adapter->GetDesc(&d);
		double budget = 0.0, usage = 0.0;
		sim::ComPtr<IDXGIAdapter3> adapter3;
		DXGI_QUERY_VIDEO_MEMORY_INFO memory{};
		if (SUCCEEDED(adapter.As(&adapter3)) && SUCCEEDED(adapter3->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &memory))) {
			budget = static_cast<double>(memory.Budget) / 1e9;
			usage = static_cast<double>(memory.CurrentUsage) / 1e9;
		}
		log::info(L"[診断] GPU：%ls、VRAM %.1f GB（使ってよい量 %.1f GB、今使っている量 %.1f GB）", d.Description,
				  static_cast<double>(d.DedicatedVideoMemory) / 1e9, budget, usage);
	}
	sim::ComPtr<ID3D11DeviceContext> context;
	device->GetImmediateContext(&context);
	sim::ComPtr<ID3D11Multithread> multithread;
	const bool has_mt = SUCCEEDED(context.As(&multithread));
	D3D11_FEATURE_DATA_D3D11_OPTIONS2 options{};
	device->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2, &options, sizeof(options));
	log::info(L"[診断] デバイス：機能レベル 0x%x、作成フラグ 0x%x、スレッドの保護=%ls、16bit小数の画像を計算シェーダーで読み書き=%ls", static_cast<unsigned>(device->GetFeatureLevel()),
			  device->GetCreationFlags(), has_mt ? (multithread->GetMultithreadProtected() ? L"あり" : L"なし") : L"不明",
			  options.TypedUAVLoadAdditionalFormats ? L"できる" : L"できない");
	D3D11_TEXTURE2D_DESC t{};
	image->GetDesc(&t);
	log::info(L"[診断 #1] オブジェクトの画像：%ls（%d）、%ux%u、Bind=0x%x（0x80 があれば計算シェーダーで直接書ける）", format_name(t.Format), static_cast<int>(t.Format),
			  t.Width, t.Height, t.BindFlags);
}

// 自前のテクスチャが残るか、2つの渡し方、本体の状態（#1・#2）
void check_gpu(FILTER_PROC_VIDEO* video, FluidState& s) {
	ID3D11Texture2D* image = video->get_image_texture2d();
	if (!image) return;
	static std::once_flag started;
	std::call_once(started, [image] { log_start(image); });
	const bool report = s.draws == 1 || s.draws == 2 || s.draws == 10 || s.draws == 100;
	if (s.counter_failed || (s.draws > 100 && s.draws % 30 != 0)) return;

	const std::lock_guard lock(gpu().mutex);
	auto& device = gpu().device;
	if (!device.device()) return;  // 描く所でもう理由をログに出している
	std::wstring error;
	float value = -1.0f;
	bool ok = true;
	sim::StateSnapshot before, after;
	before.capture(device.context());
	{
		const sim::StateScope scope(device);
		ok = s.counter.step(device, value, error);
	}
	after.capture(device.context());
	if (report || !ok || value != static_cast<float>(s.counter.expected())) {
		if (!ok || value != static_cast<float>(s.counter.expected())) s.counter_failed = true;
		log::info(L"[診断 #1] 自前のテクスチャ：%d 回目の描画で GPU の値 %.0f（期待 %d）→ %ls %ls", s.draws, static_cast<double>(value), s.counter.expected(),
				  s.counter_failed ? L"残っていない" : L"残っている", error.c_str());
		const std::wstring diff = before.diff(after);
		log::info(L"[診断 #2] 計算の前と後の本体の状態：%ls", diff.empty() ? L"同じ" : (L"違う（" + diff + L"）").c_str());
	}
	if (s.draws != 1) return;
	// 渡し方を2つとも試し、真ん中の1画素を読んで確かめる。最後に直接書く方が残っても、絵は同じ色
	D3D11_TEXTURE2D_DESC d{};
	image->GetDesc(&d);
	float drawn[4] = {};
	{
		const sim::StateScope scope(device);
		if (!sim::read_pixel(device, image, d.Width / 2, d.Height / 2, drawn, error)) {
			log::info(L"[診断 #1] オブジェクトの画像を読めない：%ls", error.c_str());
			return;
		}
		sim::Painter painter;
		for (const auto how : { sim::Handover::Copy, sim::Handover::Direct }) {
			const float probe[4] = { 0.25f, 0.5f, 2.0f, 1.0f };
			float got[4] = {};
			std::wstring reason;
			const bool done = painter.fill(device, image, probe, how, reason) &&
							  sim::read_pixel(device, image, d.Width / 2, d.Height / 2, got, reason);
			const bool same = done && std::equal(got, got + 4, probe);
			log::info(L"[診断 #1] 計算の結果をオブジェクトの画像へ渡す（%ls）：%ls 書いた(0.25, 0.5, 2, 1) 読めた(%.3g, %.3g, %.3g, %.3g) %ls",
					  how == sim::Handover::Direct ? L"直接書く" : L"写す", same ? L"できた" : L"できない", got[0], got[1], got[2], got[3], reason.c_str());
		}
		// 元の色に戻す
		const auto how = sim::Painter::can_write(image) ? sim::Handover::Direct : sim::Handover::Copy;
		if (!painter.fill(device, image, drawn, how, error)) log::info(L"[診断 #1] 元の色に戻せない：%ls", error.c_str());
	}
}

unsigned long long hash_values(const ui::ItemSet& set) {
	unsigned long long h = 14695981039346656037ull;
	auto add = [&h](const void* data, size_t size) { h = h * 31 + hash_text({ static_cast<const char*>(data), size }); };
	for (const auto& i : set.infos) {
		switch (i.type) {
		case ui::ItemInfo::kTrack: add(&static_cast<FILTER_ITEM_TRACK*>(i.item)->value, sizeof(double)); break;
		case ui::ItemInfo::kCheck: add(&static_cast<FILTER_ITEM_CHECK*>(i.item)->value, sizeof(bool)); break;
		case ui::ItemInfo::kSelect: add(&static_cast<FILTER_ITEM_SELECT*>(i.item)->value, sizeof(int)); break;
		case ui::ItemInfo::kColor: add(&static_cast<FILTER_ITEM_COLOR*>(i.item)->value.code, sizeof(int)); break;
		default: break;
		}
	}
	return h;
}

// 設定の文字列を毎回読めるか、変えると必ず変わるか（#10）。変わったら、覚えた過去の値を捨てる
void check_alias(FILTER_PROC_VIDEO* video, FluidState& s) {
	EDIT_SECTION* edit = video->edit;
	if (!edit || !edit->get_object_alias) return;
	const auto start = Clock::now();
	const char* text = edit->get_object_alias(video->object->handle);
	const double ms = ms_since(start);
	if (!text) {
		if (first(s, "alias")) log::info(L"[診断 #10] get_object_alias が読めない（%ls）", state_label(host().edit_state()));
		return;
	}
	const std::string_view alias = text;
	const auto hash = hash_text(alias);
	const auto values = hash_values(ui::fluid_set());
	const int frame = video->object->frame;
	s.alias_ms_sum += ms;
	s.alias_ms_max = std::max(s.alias_ms_max, ms);
	if (++s.alias_count == 1 || s.alias_count == 100)
		log::info(L"[診断 #10] get_object_alias：%d 回、平均 %.3f ms、最大 %.3f ms、長さ %d バイト", s.alias_count, s.alias_ms_sum / s.alias_count, s.alias_ms_max,
				  static_cast<int>(alias.size()));
	if (host().saving() && first(s, "alias_save")) log::info(L"[診断 #10] get_object_alias は書き出し中も読めた（%.3f ms）", ms);
	const bool alias_changed = s.alias_hash != 0 && s.alias_hash != hash;
	const bool values_changed = s.values_hash != 0 && s.values_hash != values && s.alias_frame == frame;	// 移動があると値は毎フレーム変わる
	if ((alias_changed || values_changed) && s.alias_logs < 20) {
		s.alias_logs++;
		log::info(L"[診断 #10] 同じフレームで設定の値=%ls、文字列=%ls%ls", values_changed ? L"変わった" : L"同じ", alias_changed ? L"変わった" : L"同じ",
				  values_changed && !alias_changed ? L" ← 文字列では気づけない" : L"");
	}
	if (alias_changed) {
		s.track.clear();
		s.self_pose.clear();
	}
	s.alias_hash = hash;
	s.values_hash = values;
	s.alias_frame = frame;
}

constexpr LPCWSTR kTrackName = L"発生源1::X";

// トラックのフレーム番号の基準と、過去の値（#4）
void check_track(FILTER_PROC_VIDEO* video, FluidState& s) {
	EDIT_SECTION* edit = video->edit;
	const OBJECT_INFO* o = video->object;
	if (!edit || !edit->get_effect_track_value || !o->effect_handle) {
		if (first(s, "track_none")) log::info(L"[診断 #4] get_effect_track_value かエフェクトのハンドルがない");
		return;
	}
	const double now = ui::fluid().source[0].x->value;
	double by_object = 0.0, by_scene = 0.0;
	const bool ok_object = edit->get_effect_track_value(o->effect_handle, kTrackName, o->frame, &by_object);
	const bool ok_scene = edit->get_effect_track_value(o->effect_handle, kTrackName, o->frame + o->frame_s, &by_scene);
	if (first(s, "track_name"))
		log::info(L"[診断 #4] \"%ls\" を読む：%ls（今の値 %.2f、オブジェクト基準 %.2f、シーン基準 %.2f）", kTrackName, ok_object || ok_scene ? L"読めた" : L"読めない", now,
				  by_object, by_scene);
	if (!ok_object && !ok_scene) return;
	const bool match_object = ok_object && std::abs(by_object - now) < 0.06, match_scene = ok_scene && std::abs(by_scene - now) < 0.06;
	if (match_object != match_scene) {
		const FrameBase base = match_object ? FrameBase::Object : FrameBase::Scene;
		if (g_frame_base.exchange(base) != base)
			log::info(L"[診断 #4] get_effect_track_value のフレーム番号は%ls基準（今の値 %.2f、オブジェクト基準 %.2f、シーン基準 %.2f）",
					  base == FrameBase::Object ? L"オブジェクト" : L"シーン", now, by_object, by_scene);
	}
	const FrameBase base = g_frame_base;
	const int past = o->frame - PastCheck::kBack;
	const PastCheck::Values current{ now };
	if (base != FrameBase::Unknown && s.track.has(past)) {
		double v = 0.0;
		edit->get_effect_track_value(o->effect_handle, kTrackName, past + (base == FrameBase::Scene ? o->frame_s : 0), &v);
		if (s.track.compare(past, current, { v }))
			log::info(L"[診断 #4] %d フレーム前のトラックの値：描いたときの値と一致 %d / %d（差の最大 %.3f）", PastCheck::kBack, s.track.matched, s.track.compared, s.track.worst);
	}
	s.track.remember(o->frame, current);
}

PastCheck::Values pose_values(const OBJECT_IMAGE_PARAM& p) { return { p.x, p.y, p.z, p.rz, p.sx, p.sy, p.cx, p.cy }; }

std::wstring pose_text(const OBJECT_IMAGE_PARAM& p) {
	wchar_t b[256];
	std::swprintf(b, std::size(b), L"X=%.1f Y=%.1f Z=%.1f 回転=(%.1f, %.1f, %.1f) 拡大率=(%.3f, %.3f) 中心=(%.1f, %.1f) 不透明度=%.2f", p.x, p.y, p.z, p.rx, p.ry, p.rz,
				  p.sx, p.sy, p.cx, p.cy, p.alpha);
	return b;
}

// 出力項目の過去の位置（#5・#6）。handle が nullptr なら自分
void check_pose(FILTER_PROC_VIDEO* video, OBJECT_HANDLE handle, const wchar_t* label, const wchar_t* number, PastCheck& check, bool& failed) {
	if (!video->get_output_image_param) return;
	const int frame = video->object->frame + video->object->frame_s;
	const double frame_seconds = static_cast<double>(video->scene->scale) / std::max(video->scene->rate, 1);
	OBJECT_IMAGE_PARAM now{}, past{};
	if (!video->get_output_image_param(handle, 0.0, &now, sizeof(now))) {
		if (!failed) log::info(L"[診断 %ls] %lsの今の位置を読めない", number, label);
		failed = true;
		return;
	}
	const int back = frame - PastCheck::kBack;
	if (check.has(back)) {
		if (!video->get_output_image_param(handle, -PastCheck::kBack * frame_seconds, &past, sizeof(past))) {
			if (!failed) log::info(L"[診断 %ls] %lsの %d フレーム前の位置を読めない", number, label, PastCheck::kBack);
			failed = true;
		} else if (check.compare(back, pose_values(now), pose_values(past))) {
			log::info(L"[診断 %ls] %lsの %d フレーム前の位置：描いたときの位置と一致 %d / %d（差の最大 %.3f）。今 %ls／%d フレーム前 %ls", number, label, PastCheck::kBack,
					  check.matched, check.compared, check.worst, pose_text(now).c_str(), PastCheck::kBack, pose_text(past).c_str());
		}
	}
	check.remember(frame, pose_values(now));
}

// グループ制御の分が位置に入るか（#5）
void check_group(FILTER_PROC_VIDEO* video, FluidState& s) {
	if (!video->object->is_group_target() || !video->get_group_matrix || s.group_logs >= 6 || s.draws % 10 != 1) return;
	struct alignas(16) Matrix {	 // DirectX::XMMATRIX と同じ並び（行ごとに4つ）
		float m[4][4];
	} matrix{};
	OBJECT_IMAGE_PARAM p{};
	if (!video->get_group_matrix(reinterpret_cast<DirectX::XMMATRIX*>(&matrix)) || !video->get_output_image_param(nullptr, 0.0, &p, sizeof(p))) return;
	s.group_logs++;
	const auto& m = matrix.m;
	log::info(L"[診断 #5] グループ制御あり：行列=[%.3f %.3f %.3f %.3f][%.3f %.3f %.3f %.3f][%.3f %.3f %.3f %.3f][%.3f %.3f %.3f %.3f]、get_output_image_param は %ls", m[0][0],
			  m[0][1], m[0][2], m[0][3], m[1][0], m[1][1], m[1][2], m[1][3], m[2][0], m[2][1], m[2][2], m[2][3], m[3][0], m[3][1], m[3][2], m[3][3],
			  pose_text(p).c_str());
}

// 600フレーム×100項目を読む時間（#4）、全項目の文字列を読む時間（#10）
void measure_reads(FILTER_PROC_VIDEO* video) {
	EDIT_SECTION* edit = video->edit;
	const EFFECT_HANDLE effect = video->object->effect_handle;
	if (!edit || !effect || !edit->get_effect_track_value) return;
	std::vector<LPCWSTR> names;
	for (const auto& i : ui::fluid_set().infos)
		if (i.type == ui::ItemInfo::kTrack && i.use == ui::Use::Sim && names.size() < 100) names.push_back(i.name);
	int ok = 0, read = 0;
	double v = 0.0, ms = 0.0;
	int frames = 0;
	const auto start = Clock::now();
	for (; frames < 600 && ms < 2000.0; frames++) {	 // 2秒を超えたら止めて、そこまでで見積もる
		for (LPCWSTR n : names) {
			ok += edit->get_effect_track_value(effect, n, frames, &v) ? 1 : 0;
			read++;
		}
		ms = ms_since(start);
	}
	if (frames > 0)
		log::info(L"[診断 #4] トラックを読む時間：%d 項目×%d フレームで %.1f ms（読めた %d / %d）。600フレームなら約 %.0f ms", static_cast<int>(names.size()), frames, ms, ok, read,
				  ms * 600.0 / frames);
	if (!edit->get_effect_item_value) return;
	const auto start2 = Clock::now();
	int texts = 0;
	std::string example;
	for (const auto& i : ui::fluid_set().infos)
		if (const char* t = edit->get_effect_item_value(effect, i.name)) {
			texts++;
			if (i.item == ui::fluid().source[0].x) example = t;
		}
	log::info(L"[診断 #10] get_effect_item_value で全項目：%.2f ms（読めた %d / %d）。\"%ls\" の値の形 \"%ls\"", ms_since(start2), texts,
			  static_cast<int>(ui::fluid_set().infos.size()), kTrackName, to_wide(example).c_str());
}

// 今は終わっているオブジェクトを、過去のオフセットで見つけられるか（#6）
void scan_past_objects(FILTER_PROC_VIDEO* video) {
	if (!video->get_image_object || !video->get_output_image_param) return;
	const double now = static_cast<double>(video->object->frame_s + video->object->frame) * video->scene->scale / std::max(video->scene->rate, 1);
	int found = 0, readable = 0, logs = 0;
	for (int layer = 0; layer < 20; layer++) {
		const OBJECT_HANDLE current = video->get_image_object(layer, 0.0);
		OBJECT_HANDLE last = nullptr;
		for (int i = 1; i <= 60 && i * 0.5 <= now; i++) {
			const OBJECT_HANDLE h = video->get_image_object(layer, -0.5 * i);
			if (!h || h == current || h == last) continue;
			last = h;
			found++;
			OBJECT_IMAGE_PARAM p{};
			const bool ok = video->get_output_image_param(h, -0.5 * i, &p, sizeof(p));
			readable += ok ? 1 : 0;
			if (logs++ < 5)
				log::info(L"[診断 #6] 今は出ていないオブジェクト：レイヤー%d の %.1f 秒前 → 位置を%ls %ls", layer + 1, 0.5 * i, ok ? L"読めた" : L"読めない",
						  ok ? pose_text(p).c_str() : L"");
		}
	}
	log::info(L"[診断 #6] 過去にあって今は出ていないオブジェクト：%d 個見つかり、%d 個の位置を読めた（1つもなければ、先に終わる物を手前に置いて試す）", found, readable);
}

} // namespace

//----------------------------------------------------------------------

std::atomic<int> g_redraw_method{ 0 };
std::atomic<int> g_fluid_draws{ 0 };

FrameBase frame_base() { return g_frame_base; }

std::wstring to_wide(const char* utf8) {
	const int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
	if (n <= 1) return {};
	std::wstring w(static_cast<size_t>(n), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, utf8, -1, w.data(), n);
	w.resize(static_cast<size_t>(n) - 1);
	return w;
}

void PastCheck::clear() {
	seen_.clear();
	compared = matched = 0;
	worst = 0.0;
}

void PastCheck::remember(int frame, const Values& v) {
	if (seen_.size() > 5000) seen_.clear();
	seen_[frame] = v;
}

bool PastCheck::compare(int frame, const Values& now, const Values& v) {
	const Values& then = seen_.at(frame);
	double moved = 0.0, error = 0.0;
	for (int i = 0; i < kValues; i++) {
		moved = std::max(moved, std::abs(now[static_cast<size_t>(i)] - then[static_cast<size_t>(i)]));
		error = std::max(error, std::abs(v[static_cast<size_t>(i)] - then[static_cast<size_t>(i)]));
	}
	if (moved < 0.5) return false;	// 動いていないと、過去の値か今の値か分からない
	compared++;
	if (error < 0.06) matched++;
	worst = std::max(worst, error);
	return compared == kEnough;
}

void override_color(float color[4]) {
	// 方法A〜E：赤・緑・青・黄・紫（docs/06 の手順と同じ順）
	static constexpr float kColors[][3] = { { 1, 0, 0 }, { 0, 1, 0 }, { 0, 0, 1 }, { 1, 1, 0 }, { 1, 0, 1 } };
	const int m = g_redraw_method;
	if (m >= 1 && m <= static_cast<int>(std::size(kColors))) std::copy_n(kColors[m - 1], 3, color);
}

CallScope::CallScope(FILTER_PROC_VIDEO* video, Effect effect) {
	const int state = host().edit_state();
	const OBJECT_INFO* o = video->object;
	const SCENE_INFO* scene = video->scene;
	UINT fw = 0, fh = 0;
	if (video->get_framebuffer_texture2d) {
		if (ID3D11Texture2D* t = video->get_framebuffer_texture2d()) {
			D3D11_TEXTURE2D_DESC d{};
			t->GetDesc(&d);
			fw = d.Width;
			fh = d.Height;
		}
	}
	const std::lock_guard lock(g_calls.mutex);
	flush_calls(state);
	g_calls.inside++;
	g_calls.most_inside = std::max(g_calls.most_inside, g_calls.inside);
	const DWORD thread = GetCurrentThreadId();
	const int scene_frame = o->frame + o->frame_s;
	if (scene->is_reference_frame()) {
		if (g_calls.references++ < 16)
			log::info(L"[診断 #13] 参照フレームの描画：%ls フレーム=%d 時間=%.4f 起点のフレーム=%d（直前の普通の描画=%d）描画ID=%lld スレッド=%lu", effect_label(effect), scene_frame,
					  o->time, o->origin_frame, g_calls.last_normal, static_cast<long long>(scene->rendering_id), static_cast<unsigned long>(thread));
	} else {
		g_calls.last_normal = scene_frame;
		g_calls.orders[{ static_cast<int>(effect), o->effect_id, o->id, o->index }].add(scene_frame, thread);
	}
	wchar_t size[200];
	std::swprintf(size, std::size(size), L"シーン %dx%d、描画先 %ux%u、%d/%d fps", scene->width, scene->height, fw, fh, scene->rate, scene->scale);
	if (g_calls.scene != size && g_calls.scene_logs < 30) {
		g_calls.scene = size;
		g_calls.scene_logs++;
		log::info(L"[診断 #12] %ls（%ls）", size, state_label(state));
	}
}

CallScope::~CallScope() {
	const std::lock_guard lock(g_calls.mutex);
	g_calls.inside--;
}

void on_create(Effect effect, int64_t id) { log_life(effect, id, true); }
void on_destroy(Effect effect, int64_t id) { log_life(effect, id, false); }

void fluid_frame(FILTER_PROC_VIDEO* video, FluidState& s) {
	s.draws++;
	g_fluid_draws++;
	record_batch_draw(video);
	check_gpu(video, s);
	if (video->scene->is_reference_frame()) return;	 // 時刻の違う描画で、覚えた値を混ぜない
	check_alias(video, s);
	check_track(video, s);
	check_pose(video, nullptr, L"自分", L"#5", s.self_pose, s.pose_failed);
	check_group(video, s);

	const int target_layer = static_cast<int>(std::lround(ui::fluid_diag().target_layer->value)) - 1;  // 画面の番号は1から、関数の番号は0から
	const bool has_target = target_layer >= 0 && target_layer != video->object->layer;
	const OBJECT_HANDLE target = has_target && video->get_image_object ? video->get_image_object(target_layer, 0.0) : nullptr;
	const int scene_frame = video->object->frame + video->object->frame_s;
	if (target) {
		check_pose(video, target, L"相手", L"#6", s.target_pose, s.target_failed);
		// あとで過去の絵を作り直して比べるために、今の絵を縮めて覚える
		Thumb t;
		wchar_t source[32];
		std::swprintf(source, std::size(source), L"layer:%d+", target_layer);
		if (video->copy_image_resource(L"resource:f2d_diag_layer", source) && read_thumb(video, L"resource:f2d_diag_layer", t)) {
			if (s.target_images.size() > 1000) s.target_images.clear();
			s.target_images[scene_frame] = t;
		}
		video->release_image_resource(L"resource:f2d_diag_layer");
	}
	const bool saving = host().saving();
	if (!saving) s.save_checked = false;
	const bool in_save = saving && !s.save_checked && target && s.target_images.count(scene_frame - PastCheck::kBack) != 0;
	if (in_save) {
		s.save_checked = true;
		log::info(L"[診断 #8] 書き出し中に調べる");
		check_rebuild(video, s, target_layer);
		check_video_file(video, target);
	}
	if (!take_run_request()) return;
	log::info(L"[診断] 「調べる」を始める（フレーム %d、相手のレイヤー %d）", scene_frame, target_layer + 1);
	measure_reads(video);
	scan_past_objects(video);
	check_bright(video);
	if (target) {
		check_rebuild(video, s, target_layer);
		check_video_file(video, target);
	} else {
		log::info(L"[診断 #8] 相手のレイヤーに画像のオブジェクトがないので、作り直しは調べない");
	}
	log::info(L"[診断] 「調べる」を終わる");
}

namespace {

// 真ん中の1画素で、1を超える明るさが届いているかを見る（#14）
void check_center(FILTER_PROC_VIDEO* video, FluidizeState& s) {
	ID3D11Texture2D* image = video->get_image_texture2d();
	if (!image) return;
	sim::ComPtr<ID3D11Device> d3d;
	image->GetDevice(&d3d);
	D3D11_TEXTURE2D_DESC d{};
	image->GetDesc(&d);
	float c[4] = {};
	std::wstring error;
	{
		const std::lock_guard lock(gpu().mutex);
		if (!gpu().device.attach(d3d.Get(), error)) return;
		const sim::StateScope scope(gpu().device);
		if (!sim::read_pixel(gpu().device, image, d.Width / 2, d.Height / 2, c, error)) return;
	}
	const double most = std::max({ c[0], c[1], c[2] });
	if (std::abs(most - s.last_center) < 0.01 || (most <= 1.0 && s.last_center <= 1.0 && s.draws > 1)) return;
	s.last_center = most;
	log::info(L"[診断 #14] 「流体化」に入ってきた絵の真ん中：(%.3f, %.3f, %.3f, %.3f) %ls", c[0], c[1], c[2], c[3],
			  most > 1.0 ? L"→ 1を超える明るさが届いている" : L"");
}

// 画面と同じ大きさの絵にして、オブジェクトの位置・拡大率・回転を打ち消す（#15）。緑の枠が画面の縁に重なれば成功
void cancel_place(FILTER_PROC_VIDEO* video, FluidizeState& s) {
	if (video->object->is_filter_object()) return;	// 大きさを変えられない。もともと画面と同じ
	OBJECT_IMAGE_PARAM out{};
	if (!video->get_output_image_param || !video->get_output_image_param(nullptr, 0.0, &out, sizeof(out)) || out.sx == 0.0f || out.sy == 0.0f) {
		if (s.place_logs++ == 0) log::info(L"[診断 #15] 自分の位置を読めない");
		return;
	}
	OBJECT_IMAGE_PARAM& p = *video->param;
	const OBJECT_IMAGE_PARAM before = p;
	const int w = video->scene->width, h = video->scene->height;
	if (!video->copy_image_resource(L"resource:f2d_diag_source", L"object")) return;
	video->set_image_data(nullptr, w, h);
	video->clear_image_resource(L"object", PIXEL_RGBA(0, 0, 0, 0));
	// 元の絵を、画面で見えていた所に置く（中心の分は、拡大と回転をしてから引く）
	const float sx = out.sx * before.sx, sy = out.sy * before.sy, rz = out.rz + before.rz;
	const float cx = (out.cx + before.cx) * sx, cy = (out.cy + before.cy) * sy;
	const float angle = rz * 3.14159265f / 180.0f, co = std::cos(angle), si = std::sin(angle);
	const float x = out.x + before.x - (cx * co - cy * si), y = out.y + before.y - (cx * si + cy * co);
	const bool drawn = video->draw_image_to_resource(L"object", L"resource:f2d_diag_source", x, y, 0, 0, 0, rz, sx, sy, 1, 1);
	video->release_image_resource(L"resource:f2d_diag_source");
	const float r = static_cast<float>(w) / 2.0f, b = static_cast<float>(h) / 2.0f, t = 8.0f;	// 枠の太さ 8px
	std::vector<VERTEX_COLOR> v;
	auto quad = [&v](float x0, float y0, float x1, float y1) {
		for (const auto& [px, py] : { std::pair{ x0, y0 }, { x1, y0 }, { x1, y1 }, { x0, y1 } }) v.push_back({ px, py, 0, 0, 1, 0, 1 });
	};
	quad(-r, -b, r, -b + t);
	quad(-r, b - t, r, b);
	quad(-r, -b + t, -r + t, b - t);
	quad(r - t, -b + t, r, b - t);
	const bool framed = video->draw_poly_to_resource(L"object", VERTEX_TYPE::QUAD_COLOR, v.data(), static_cast<int>(v.size()), nullptr);
	p.x = -out.x;
	p.y = -out.y;
	p.z = -out.z;
	p.rx = -out.rx;
	p.ry = -out.ry;
	p.rz = -out.rz;
	p.sx = 1.0f / out.sx;
	p.sy = 1.0f / out.sy;
	p.cx = -out.cx;
	p.cy = -out.cy;
	p.cz = -out.cz;
	wchar_t text[400];
	std::swprintf(text, std::size(text), L"出力項目 %ls、グループ制御=%ls、カメラ=%d、絵を置く=%ls、枠=%ls", pose_text(out).c_str(), video->object->is_group_target() ? L"あり" : L"なし",
				  video->get_camera_mode ? static_cast<int>(video->get_camera_mode()) : -1, drawn ? L"できた" : L"できない", framed ? L"できた" : L"できない");
	const std::string key(reinterpret_cast<const char*>(text), std::wcslen(text) * sizeof(wchar_t));
	if (s.last_place != key && s.place_logs < 12) {
		s.last_place = key;
		s.place_logs++;
		log::info(L"[診断 #15] 位置の打ち消し：%ls", text);
	}
}

} // namespace

void fluidize_frame(FILTER_PROC_VIDEO* video, FluidizeState& s) {
	s.draws++;
	if (video->object->width <= 0 || video->object->height <= 0) return;
	check_center(video, s);
	if (ui::fluidize_diag().cancel_place->value) cancel_place(video, s);
}

void register_events(HOST_APP_TABLE* app) {
	if (app->register_event_listener) app->register_event_listener(EVENT_TYPE::CHANGE_EDIT_STATE, nullptr, on_edit_state_event);
}

} // namespace f2d::diag

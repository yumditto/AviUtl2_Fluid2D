// 偽の本体でプラグイン（DLL）を読み込み、登録と描画が落ちずに動くかを見る
// 本物の AviUtl2 の動きを確かめる物ではない。GPUはソフトウェアの WARP を使う
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "core/half.h"
#include "sdk.h"

using Microsoft::WRL::ComPtr;

namespace {

int g_failed = 0, g_passed = 0;

void check(bool ok, const std::string& what) {
	if (ok) {
		g_passed++;
		return;
	}
	g_failed++;
	std::fprintf(stderr, "NG: %s\n", what.c_str());
}

std::string narrow(const std::wstring& w) {
	std::string s(w.size() * 3 + 1, '\0');
	const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), static_cast<int>(s.size()), nullptr, nullptr);
	s.resize(n > 0 ? static_cast<size_t>(n) - 1 : 0);
	return s;
}

//----------------------------------------------------------------------
// ログ

std::vector<std::string> g_log;
int g_log_errors = 0;

void on_log(LOG_HANDLE*, LPCWSTR text) { g_log.push_back(narrow(text)); }
void on_log_error(LOG_HANDLE*, LPCWSTR text) {
	g_log.push_back("(error) " + narrow(text));
	g_log_errors++;
}

// 全部の言葉が入った行があるか
bool logged(std::initializer_list<const char*> words) {
	return std::any_of(g_log.begin(), g_log.end(), [&](const std::string& line) {
		return std::all_of(words.begin(), words.end(), [&](const char* w) { return line.find(w) != std::string::npos; });
	});
}

//----------------------------------------------------------------------
// 本体の画像

ComPtr<ID3D11Device> g_device;
ComPtr<ID3D11DeviceContext> g_context;
std::map<std::wstring, ComPtr<ID3D11Texture2D>> g_images;

struct Color {
	float v[4];
};

ComPtr<ID3D11Texture2D> create_image(int width, int height, const Color& color) {
	D3D11_TEXTURE2D_DESC d{};
	d.Width = static_cast<UINT>(width);
	d.Height = static_cast<UINT>(height);
	d.MipLevels = d.ArraySize = 1;
	d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
	d.SampleDesc.Count = 1;
	d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS;
	ComPtr<ID3D11Texture2D> t;
	ComPtr<ID3D11RenderTargetView> view;
	if (FAILED(g_device->CreateTexture2D(&d, nullptr, &t)) || FAILED(g_device->CreateRenderTargetView(t.Get(), nullptr, &view))) return nullptr;
	g_context->ClearRenderTargetView(view.Get(), color.v);
	return t;
}

ID3D11Texture2D* image(LPCWSTR name) {
	const auto i = g_images.find(name ? name : L"object");
	return i == g_images.end() ? nullptr : i->second.Get();
}

bool read_image(ID3D11Texture2D* texture, std::vector<uint16_t>& out, int& width, int& height) {
	D3D11_TEXTURE2D_DESC d{};
	texture->GetDesc(&d);
	width = static_cast<int>(d.Width);
	height = static_cast<int>(d.Height);
	d.Usage = D3D11_USAGE_STAGING;
	d.BindFlags = 0;
	d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
	ComPtr<ID3D11Texture2D> staging;
	if (FAILED(g_device->CreateTexture2D(&d, nullptr, &staging))) return false;
	g_context->CopyResource(staging.Get(), texture);
	D3D11_MAPPED_SUBRESOURCE m{};
	if (FAILED(g_context->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) return false;
	out.resize(static_cast<size_t>(width) * static_cast<size_t>(height) * 4);
	for (int y = 0; y < height; y++)
		std::memcpy(out.data() + static_cast<size_t>(y * width) * 4, static_cast<const char*>(m.pData) + static_cast<size_t>(y) * m.RowPitch, static_cast<size_t>(width) * 8);
	g_context->Unmap(staging.Get(), 0);
	return true;
}

std::vector<float> values(ID3D11Texture2D* texture) {
	std::vector<uint16_t> pixels;
	int w = 0, h = 0;
	std::vector<float> out;
	if (!texture || !read_image(texture, pixels, w, h)) return out;
	for (const uint16_t p : pixels) out.push_back(f2d::half_to_float(p));
	return out;
}

//----------------------------------------------------------------------
// 描画

constexpr int kWidth = 320, kHeight = 180, kStart = 30, kEnd = 149, kFps = 60;

FILTER_PLUGIN_TABLE* g_tables[2] = {};
EDIT_HANDLE g_handle{};
EDIT_SECTION g_edit{};
FILTER_PROC_VIDEO g_video{};
SCENE_INFO g_scene{};
OBJECT_INFO g_object{};
OBJECT_IMAGE_PARAM g_param{};
void (*g_clear_cache)(EDIT_SECTION*) = nullptr;
EDIT_INFO g_info{};
int g_state = EDIT_HANDLE::EDIT_STATE_EDIT;
int g_redraws = 0;	// 描き直しを頼まれた数（カーソルが同じ位置に置き直された数）

// 置かれたアンカー
struct Anchor {
	float x, y;
	int flag;
	std::vector<char> param;
	void (*moved)(ANCHOR_SECTION*);
};
ANCHOR_HANDLE g_anchor{};
std::map<int, Anchor> g_anchors;
int g_lines = 0, g_focus = 0, g_written = -1;	 // 引かれた線の数、選んでいる区間、書かれた値の番号

// 項目に付けた移動。区間の始まりのシーンのフレーム → 値。間はまっすぐ移る
std::map<std::wstring, std::map<int, double>> g_moves;
int g_track_reads = 0;	// 過去の値を読まれた数

template <typename T>
T* item(int table, const wchar_t* name) {
	for (void** p = g_tables[table]->items; *p; p++) {
		auto* i = static_cast<T*>(*p);
		const std::wstring type = i->type;
		if (type != L"group" && type != L"hiderule" && std::wcscmp(i->name, name) == 0) return i;
	}
	check(false, "項目がない：" + narrow(name));
	return nullptr;
}

// 移動を付けた項目の、シーンのフレームでの値。始まりより前と終わりより後ろは、本物と同じように延長する
double moved(const std::map<int, double>& points, double frame) {
	auto b = std::next(points.begin());
	while (std::next(b) != points.end() && b->first < frame) ++b;
	const auto a = std::prev(b);
	return a->second + (b->second - a->second) * (frame - a->first) / (b->first - a->first);
}

void setup_edit() {
	auto& e = g_edit;
	e.get_effect_item_value = [](EFFECT_HANDLE, LPCWSTR name) -> LPCSTR {
		static std::string text;
		const auto move = g_moves.find(name);
		text = "";
		if (move == g_moves.end()) return (text = std::to_string(item<FILTER_ITEM_TRACK>(0, name)->value)).c_str();
		for (const auto& [frame, value] : move->second) text += std::to_string(value) + ",";
		return (text += "直線移動,0").c_str();
	};
	e.get_effect_track_value = [](EFFECT_HANDLE, LPCWSTR name, double frame, double* value) {
		const auto move = g_moves.find(name);
		*value = move == g_moves.end() ? item<FILTER_ITEM_TRACK>(0, name)->value : moved(move->second, frame);
		g_track_reads++;
		return true;
	};
	// 中間点は、どの項目でも同じ位置にある
	e.get_object_section_num = [](OBJECT_HANDLE) { return g_moves.empty() ? 1 : static_cast<int>(g_moves.begin()->second.size()) - 1; };
	e.get_object_section_frame = [](OBJECT_HANDLE, int section) { return g_moves.empty() ? kStart : std::next(g_moves.begin()->second.begin(), section)->first; };
	e.get_focus_object_section = [] { return g_focus; };
	e.find_effect = [](OBJECT_HANDLE, LPCWSTR name) -> EFFECT_HANDLE { return std::wcscmp(name, L"流体") == 0 ? &g_tables[0] : nullptr; };
	e.get_effect_id = [](EFFECT_HANDLE) -> int64_t { return 11; };
	g_info.layer = 2;
	g_info.frame = 77;
	e.info = &g_info;
	e.set_cursor_layer_frame = [](int layer, int frame) { g_redraws += layer == 2 && frame == 77 ? 1 : 100; };
	g_handle.get_edit_state = [] { return g_state; };
	g_handle.call_edit_section_param = [](void* param, void (*edit)(void*, EDIT_SECTION*)) {
		edit(param, &g_edit);
		return true;
	};
}

void setup_video() {
	auto& v = g_video;
	v.scene = &g_scene;
	v.object = &g_object;
	v.param = &g_param;
	v.edit = &g_edit;
	v.anchor = &g_anchor;
	g_anchor.set_anchor_move_point = [](int index, float x, float y, float, int flag, void (*moved)(ANCHOR_SECTION*)) { g_anchors[index] = { x, y, flag, {}, moved }; };
	g_anchor.set_anchor_move_point_param = [](int index, float x, float y, float, int flag, void* param, int size, void (*moved)(ANCHOR_SECTION*)) {
		g_anchors[index] = { x, y, flag, { static_cast<char*>(param), static_cast<char*>(param) + size }, moved };
	};
	g_anchor.set_anchor_line = [](float, float, float, float, float, float, int) { g_lines++; };
	v.set_image_data = [](const PIXEL_RGBA*, int w, int h) { g_images[L"object"] = create_image(w, h, Color{}); };
	v.get_image_texture2d = [] { return image(L"object"); };
	v.clear_image_resource = [](LPCWSTR name, PIXEL_RGBA c) {
		D3D11_TEXTURE2D_DESC d{};
		image(name)->GetDesc(&d);
		g_images[name] = create_image(static_cast<int>(d.Width), static_cast<int>(d.Height), { { c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f } });
		return true;
	};
}

// scene_frame を描いて、できた絵を返す
std::vector<float> draw(int table, int scene_frame, void* userdata) {
	g_scene.width = kWidth;
	g_scene.height = kHeight;
	g_scene.rate = kFps;
	g_scene.scale = 1;
	g_scene.rendering_id++;
	g_object.effect_id = 11 + table;
	g_object.frame_s = kStart;
	g_object.frame_e = kEnd;
	g_object.frame = scene_frame - kStart;
	g_object.frame_total = kEnd - kStart + 1;
	g_object.effect_handle = &g_tables[table];
	g_object.handle = &g_object;
	g_object.width = kWidth;
	g_object.height = kHeight;
	g_param.sx = g_param.sy = g_param.sz = g_param.alpha = 1.0f;
	g_video.userdata = userdata;
	for (const auto& [name, points] : g_moves) item<FILTER_ITEM_TRACK>(0, name.c_str())->value = moved(points, scene_frame);
	g_anchors.clear();
	g_lines = 0;
	check(g_tables[table]->func_proc_video(&g_video), "描けた");
	return values(image(L"object"));
}

// 「キャッシュを消す」を押し、ログに出た「計算した数」を返す
int clear_cache() {
	auto* const button = item<FILTER_ITEM_BUTTON>(0, L"品質::キャッシュを消す");
	button->callback2(&g_edit, nullptr, g_tables[0]->name, button->name);
	const std::string key = "計算した数 ";
	const size_t at = g_log.back().find(key);
	check(at != std::string::npos, "キャッシュを消すボタンのログ");
	check(g_log.back().find("違った数 0") != std::string::npos, "計算し直しても同じ結果");
	return at == std::string::npos ? 0 : std::atoi(g_log.back().c_str() + at + key.size());
}

// 移動と中間点を付けた項目
void test_moves(void* fluid) {
	constexpr int kLast = kStart + 60, kMiddle = kStart + 40;
	const auto fresh = [&](int frame) {	 // 別に作った物で、その1フレームだけを描く
		void* other = g_tables[0]->func_create(21);
		auto pixels = draw(0, frame, other);
		g_tables[0]->func_destroy(21, other);
		return pixels;
	};
	g_moves[L"発生源1::X"] = { { kStart, -80.0 }, { kMiddle, 80.0 }, { kEnd, 80.0 } };
	int before = clear_cache();
	for (int frame = kStart; frame <= kLast; frame++) draw(0, frame, fluid);
	const auto last = draw(0, kLast, fluid), middle = draw(0, kMiddle - 5, fluid);
	check(clear_cache() - before == 120, "移動があっても、1フレームずつ計算する（始まる前の60も）");
	check(last == fresh(kLast) && middle == fresh(kMiddle - 5), "移動があっても、頭から・途中から・戻りで同じ絵");
	check(draw(0, kLast, fluid) == last, "消したあとも同じ絵");

	// 中間点より後ろだけを変えたら、前は計算し直さない
	before = clear_cache();
	draw(0, kLast, fluid);
	g_moves[L"発生源1::X"] = { { kStart, -80.0 }, { kMiddle, 80.0 }, { kEnd, -80.0 } };
	const auto changed = draw(0, kLast, fluid);
	check(changed != last && changed == fresh(kLast), "後ろを変えた絵");
	check(clear_cache() - before == 120 + 20, "変えた所から後ろだけを計算する");

	// 変わっていなければ、過去の値を全部は読まない
	draw(0, kLast, fluid);
	g_track_reads = 0;
	draw(0, kLast, fluid);
	check(g_track_reads < 60, "変わっていないときに読む数：" + std::to_string(g_track_reads));
	g_moves.clear();
	item<FILTER_ITEM_TRACK>(0, L"発生源1::X")->value = 0.0;

	// 本体の「キャッシュを破棄」
	const size_t lines = g_log.size();
	g_clear_cache(&g_edit);
	check(g_log.size() == lines + 1 && g_log.back().find("キャッシュを消した") != std::string::npos, "本体のキャッシュを破棄");
}

// アンカーをつまんで動かす。本体と同じように、項目の値を書き換える
void drag(int index, float x, float y) {
	const auto a = g_anchors.find(index);
	check(a != g_anchors.end(), "アンカーがない：" + std::to_string(index));
	if (a == g_anchors.end()) return;
	ANCHOR_SECTION section{};
	section.index = index;
	section.x = x;
	section.y = y;
	section.origin_x = a->second.x;
	section.origin_y = a->second.y;
	section.param = a->second.param.data();
	section.edit = &g_edit;
	section.object = &g_object;
	section.set_filter_item_track_value = [](void* target, int section_index, float value) {
		auto* track = static_cast<FILTER_ITEM_TRACK*>(target);
		g_written = section_index;
		const auto move = g_moves.find(track->name);
		if (move == g_moves.end()) track->value = value;
		else std::next(move->second.begin(), section_index)->second = value;
	};
	a->second.moved(&section);
}

// 発生源4つ、アンカー、画面の端
void test_sources(void* fluid) {
	constexpr int kFrame = kStart + 5, kSteps = 60 + 5;
	const auto track = [](const std::wstring& name) { return item<FILTER_ITEM_TRACK>(0, name.c_str()); };
	const auto select = [](const std::wstring& name, int value) { item<FILTER_ITEM_SELECT>(0, name.c_str())->value = value; };
	const auto close = [](double a, double b) { return std::abs(a - b) < 0.01; };
	const auto smoke = [](const std::vector<float>& pixels, double x, double y) {	// 画面の真ん中からの位置の、不透明度
		return pixels[(static_cast<size_t>(kHeight / 2 + y) * kWidth + static_cast<size_t>(kWidth / 2 + x)) * 4 + 3];
	};
	const auto fresh = [&](int frame) {
		void* other = g_tables[0]->func_create(31);
		auto pixels = draw(0, frame, other);
		g_tables[0]->func_destroy(31, other);
		return pixels;
	};

	const auto first = draw(0, kFrame, fluid);
	check(g_anchors.size() == 2 && g_anchors[0].x == 0.0f && g_anchors[0].y == 50.0f && g_anchors[0].flag == 0 && g_lines > 8, "点の発生源のアンカー");
	check(g_anchors[2].flag == ANCHOR_HANDLE::FLAG_SMALL_POINT && close(g_anchors[2].x, 0.0) && g_anchors[2].y < 0.0f, "向きのアンカーは、上向き");
	drag(0, -60.0f, 20.0f);
	check(track(L"発生源1::X")->value == -60.0 && track(L"発生源1::Y")->value == 20.0, "ドラッグで位置が変わる");
	const auto dragged = draw(0, kFrame, fluid);
	check(smoke(dragged, -60, 20) > 0.7f && smoke(dragged, 0, 50) == 0.0f && dragged != first && dragged == fresh(kFrame), "動かした所から煙が出る");
	drag(2, 100.0f, 20.0f);
	check(close(track(L"発生源1::向き")->value, 0.0), "ドラッグで向きが変わる");
	track(L"発生源1::向き")->value = 350.0;
	draw(0, kFrame, fluid);
	drag(2, -60.0f + 50.0f, 20.0f + 50.0f);
	check(close(track(L"発生源1::向き")->value, 405.0), "何回転もしていても、近いほうへ回る");
	drag(0, 1e9f, 0.0f);
	check(track(L"発生源1::X")->value == track(L"発生源1::X")->e, "項目の範囲を超えない");
	track(L"発生源1::向き")->value = -90.0;

	// 移動があるときは、選んでいる区間の値を書き換える
	g_moves[L"発生源1::X"] = { { kStart, -80.0 }, { kStart + 40, 80.0 }, { kEnd, 0.0 } };
	draw(0, kFrame, fluid);
	check(close(g_anchors[0].x, -60.0), "アンカーは、今のフレームの位置");
	g_focus = 1;
	drag(0, 33.0f, 20.0f);
	check(g_written == 1 && std::next(g_moves[L"発生源1::X"].begin())->second == 33.0, "選んでいる区間の値");
	g_focus = 0;
	g_moves.clear();
	track(L"発生源1::X")->value = 0.0;
	track(L"発生源1::Y")->value = 50.0;
	check(draw(0, kFrame, fluid) == first, "戻せば元の絵");

	// 使っていない項目を変えても、計算し直さない
	int before = clear_cache();
	draw(0, kFrame, fluid);
	for (const wchar_t* name : { L"発生源1::終点X", L"発生源1::幅", L"発生源1::角度", L"発生源1::間隔", L"発生源1::燃料", L"発生源2::X", L"発生源2::煙" }) track(name)->value += 20.0;
	select(L"発生源2::種類", 3);
	select(L"発生源1::辺", 1);
	check(draw(0, kFrame, fluid) == first && clear_cache() - before == kSteps, "使っていない項目では計算し直さない");

	// 4つとも使う
	select(L"発生源の数", 4);
	select(L"発生源1::種類", 1);	// 線
	select(L"発生源2::種類", 2);	// 円
	select(L"発生源3::種類", 3);	// 四角
	select(L"発生源4::種類", 4);	// 画面の辺（下）
	const struct {
		const wchar_t* name;
		double value;
	} places[] = { { L"発生源1::X", -140.0 }, { L"発生源1::Y", 0.0 }, { L"発生源1::終点X", -80.0 }, { L"発生源1::終点Y", -40.0 }, { L"発生源2::X", 0.0 }, { L"発生源2::Y", 0.0 }, { L"発生源2::大きさ", 60.0 },
				   { L"発生源3::X", 100.0 }, { L"発生源3::Y", 0.0 }, { L"発生源3::幅", 60.0 }, { L"発生源3::高さ", 30.0 }, { L"発生源3::角度", 90.0 }, { L"発生源2::煙", 100.0 } };
	for (const auto& p : places) track(p.name)->value = p.value;
	for (int k = 1; k <= 4; k++) track(L"発生源" + std::to_wstring(k) + L"::ムラ")->value = 0.0;
	item<FILTER_ITEM_COLOR>(0, L"発生源3::色")->value.code = 0x0000ff;
	const auto four = draw(0, kFrame, fluid);
	check(g_anchors.size() == 3 + 2 + 3 + 1, "4つの発生源のアンカーの数：" + std::to_string(g_anchors.size()));
	check(g_anchors[1].x == -80.0f && g_anchors[1].y == -40.0f && close(g_anchors[8 + 3].y, 30.0), "線の終点と、四角の角度のアンカー");
	check(smoke(four, -110, -20) > 0.7f && smoke(four, 29, 0) > 0.7f && smoke(four, 100, 20) > 0.7f && smoke(four, 0, 89) > 0.7f, "4つとも煙が出る");
	const size_t box = (static_cast<size_t>(kHeight / 2) * kWidth + kWidth / 2 + 100) * 4;
	check(four[box] < four[box + 2] - 0.1f, "3つ目の色");  // ほかの発生源の白い煙も、少し混ざる
	check(four == fresh(kFrame), "4つでも、途中から描いて同じ絵");
	drag(1, -70.0f, 10.0f);
	drag(8 + 3, 100.0f - 50.0f, 0.0f);
	check(track(L"発生源1::終点X")->value == -70.0 && track(L"発生源1::終点Y")->value == 10.0 && close(track(L"発生源3::角度")->value, 180.0), "線の終点と、四角の角度のドラッグ");
	select(L"表示", 5);
	const auto shapes = draw(0, kFrame, fluid);
	select(L"表示", 0);
	check(shapes[3] == 1.0f && shapes[box + 2] > 0.9f && shapes[box] < 0.3f, "発生源の表示");

	// 画面の端
	const auto open = draw(0, kFrame + 20, fluid);
	for (const wchar_t* side : { L"画面の端::左", L"画面の端::上", L"画面の端::右", L"画面の端::下" }) select(side, 1);
	const auto walls = draw(0, kFrame + 20, fluid);
	for (const wchar_t* side : { L"画面の端::左", L"画面の端::上", L"画面の端::右", L"画面の端::下" }) select(side, 2);
	const auto loops = draw(0, kFrame + 20, fluid);
	check(open != walls && walls != loops && open != loops && loops == fresh(kFrame + 20), "画面の端の選び方");
	for (const wchar_t* side : { L"画面の端::左", L"画面の端::上", L"画面の端::右", L"画面の端::下" }) select(side, 0);

	// 「レイヤー」は、まだ何も出さない
	select(L"発生源の数", 1);
	select(L"発生源1::種類", 5);
	const auto none = draw(0, kFrame, fluid);
	check(g_anchors.empty() && std::all_of(none.begin(), none.end(), [](float v) { return v == 0.0f; }), "「レイヤー」は、まだ何も出さない");
	select(L"発生源1::種類", 0);
	track(L"発生源1::X")->value = 0.0;
	track(L"発生源1::Y")->value = 50.0;
	track(L"発生源1::ムラ")->value = 30.0;
	check(draw(0, kFrame, fluid) == first, "元の設定に戻せば、元の絵");
}

// メインスレッドの仕事を回して、描き直しを頼まれるのを待つ。ms を過ぎても来なければ false
bool wait_redraw(int ms) {
	const int before = g_redraws;
	const ULONGLONG end = GetTickCount64() + static_cast<ULONGLONG>(ms);
	while (g_redraws == before && GetTickCount64() < end) {
		MSG m;
		while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
		Sleep(1);
	}
	return g_redraws == before + 1;
}

// 計算が間に合わないときは途中の絵に帯を重ね、描き直しを頼んで続きから進む
void test_wait(void* fluid) {
	constexpr int kFrame = kStart + 5, kSteps = 60 + 5;	 // 始まる前の1秒も入れる
	constexpr size_t kRow = static_cast<size_t>(kWidth) * 4;
	auto* const wait = item<FILTER_ITEM_TRACK>(0, L"品質::待つ時間");
	const auto right = draw(0, kFrame, fluid);
	const auto same_rows = [&](const std::vector<float>& a, int from, int to) {
		return std::equal(a.begin() + static_cast<ptrdiff_t>(kRow) * from, a.begin() + static_cast<ptrdiff_t>(kRow) * to, right.begin() + static_cast<ptrdiff_t>(kRow) * from);
	};
	const auto has_band = [&](const std::vector<float>& a) { return a[a.size() - 1] == 1.0f && a[a.size() - kRow + 3] == 1.0f; };
	check(!has_band(right), "計算が終わった絵に、帯はない");
	check(!wait_redraw(100), "計算が終わっていれば、描き直しは頼まない");
	const double before_wait = wait->value;
	wait->value = 0.0;	// 1回に1フレームだけ進む
	clear_cache();
	int draws = 1;
	auto pixels = draw(0, kFrame, fluid);
	check(has_band(pixels), "途中の絵の帯");
	const size_t bar = pixels.size() - kRow;
	check(pixels[bar + 2] > pixels[bar + kRow - 2], "帯の左の端は、進んだ分の色");
	while (has_band(pixels) && draws < 1000) {
		check(wait_redraw(2000), "途中なら、描き直しを頼む");
		pixels = draw(0, kFrame, fluid);
		draws++;
	}
	check(draws == kSteps && pixels == right, "続きから進んで、正しい絵になる：" + std::to_string(draws));
	check(!wait_redraw(100), "正しい絵になったら、もう頼まない");

	// 再生している間は頼まず、止まってから頼む
	clear_cache();
	g_state = EDIT_HANDLE::EDIT_STATE_PLAY;
	check(has_band(draw(0, kFrame, fluid)) && !wait_redraw(500), "再生中は描き直しを頼まない");
	g_state = EDIT_HANDLE::EDIT_STATE_EDIT;
	check(wait_redraw(2000), "再生が止まったら頼む");
	// 書き出しは、待つ時間によらず最後まで計算する
	g_state = EDIT_HANDLE::EDIT_STATE_SAVE;
	check(draw(0, kFrame, fluid) == right, "書き出しは最後まで計算する");

	// 書き出しの品質を変えても、プレビューの分は残る
	wait->value = before_wait;
	auto* const size = item<FILTER_ITEM_SELECT>(0, L"品質::書き出し");
	const int before = clear_cache();
	draw(0, kFrame, fluid);
	size->value = 1;  // 等倍
	const auto fine = draw(0, kFrame, fluid);
	check(fine != right && !has_band(fine), "書き出しの品質");
	g_state = EDIT_HANDLE::EDIT_STATE_EDIT;
	check(draw(0, kFrame, fluid) == right, "プレビューの絵は変わらない");
	size->value = 0;

	// キャッシュの状態：上の端に重ねる。ほかは結果の絵のまま
	auto* const view = item<FILTER_ITEM_SELECT>(0, L"表示");
	view->value = 6;
	const auto cache = draw(0, kFrame, fluid);
	view->value = 0;
	check(cache[3] == 1.0f && !same_rows(cache, 0, 10) && same_rows(cache, kHeight / 2, kHeight), "キャッシュの状態の表示");
	check(clear_cache() - before == kSteps, "書き出しの品質と表示を変えても、プレビューの分は計算し直さない");
}

template <typename T>
T load(HMODULE dll, const char* name) {
	const auto f = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
	check(f != nullptr, std::string("関数がない：") + name);
	return f;
}

bool run(const wchar_t* path) {
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
	const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &g_device, nullptr, &g_context);
	if (FAILED(hr)) return false;
	const HMODULE dll = LoadLibraryW(path);
	if (!dll) {
		std::fprintf(stderr, "DLLを読めない（%lu）\n", GetLastError());
		return false;
	}
	setup_edit();
	setup_video();

	// 本体と同じ順に呼ぶ
	static LOG_HANDLE logger{};
	logger.log = logger.info = logger.verbose = on_log;
	logger.warn = logger.error = on_log_error;
	static CACHE_HANDLE cache{};
	load<void (*)(LOG_HANDLE*)>(dll, "InitializeLogger")(&logger);
	load<void (*)(CACHE_HANDLE*)>(dll, "InitializeCache")(&cache);
	check(load<DWORD (*)()>(dll, "RequiredVersion")() == 2012400, "RequiredVersion");
	check(load<bool (*)(DWORD)>(dll, "InitializePlugin")(2012400), "InitializePlugin");
	check(load<COMMON_PLUGIN_TABLE* (*)()>(dll, "GetCommonPluginTable")() != nullptr, "GetCommonPluginTable");
	HOST_APP_TABLE app{};
	app.register_filter_plugin = [](FILTER_PLUGIN_TABLE* t) { g_tables[g_tables[0] ? 1 : 0] = t; };
	app.create_edit_handle = [] { return &g_handle; };
	app.register_clear_cache_handler = [](void (*handler)(EDIT_SECTION*)) { g_clear_cache = handler; };
	load<void (*)(HOST_APP_TABLE*)>(dll, "RegisterPlugin")(&app);
	if (!g_tables[0] || !g_tables[1]) return false;
	check(std::wcscmp(g_tables[0]->name, L"流体") == 0 && std::wcscmp(g_tables[1]->name, L"流体化") == 0, "効果の名前");

	void* fluid = g_tables[0]->func_create(11);
	item<FILTER_ITEM_TRACK>(0, L"発生源1::Y")->value = 50.0;
	auto* view = item<FILTER_ITEM_SELECT>(0, L"表示");
	item<FILTER_ITEM_TRACK>(0, L"品質::待つ時間")->value = 60.0;  // 遅い所でも、途中で止まらないように

	// 再生して、途中の絵を覚える
	std::map<int, std::vector<float>> played;
	for (int frame = kStart; frame < kStart + 70; frame++) {
		auto pixels = draw(0, frame, fluid);
		if (frame % 23 == 0) played[frame] = std::move(pixels);
	}
	const auto& last = played.rbegin()->second;
	check(last.size() == static_cast<size_t>(kWidth * kHeight * 4), "流体の大きさは画面と同じ");
	const size_t source = (static_cast<size_t>(kHeight / 2 + 50) * kWidth + kWidth / 2) * 4;  // 発生源の真ん中
	check(last[source] > 0.9f && last[source + 3] > 0.9f && last[3] == 0.0f, "発生源に煙があり、隅は透明");
	check(played.begin()->second != last, "時間がたつと変わる");
	// 戻っても、別の順でも同じ絵
	for (auto i = played.rbegin(); i != played.rend(); ++i) check(draw(0, i->first, fluid) == i->second, "逆順で同じ絵");
	// 別に作った物でも、途中から描いて同じ絵
	void* other = g_tables[0]->func_create(13);
	check(draw(0, played.rbegin()->first, other) == last, "途中から描いて同じ絵");
	g_tables[0]->func_destroy(13, other);

	// 色を変える
	auto* color = item<FILTER_ITEM_COLOR>(0, L"発生源1::色");
	color->value.code = 0xff0000;
	const auto red = draw(0, played.rbegin()->first, fluid);
	check(red[source] == last[source] && red[source + 1] == 0.0f && red[source + 3] == last[source + 3], "発生源の色");
	color->value.code = 0xffffff;

	// 表示を変える
	view->value = 1;
	check(draw(0, played.rbegin()->first, fluid)[3] == 1.0f, "流速の表示");
	view->value = 2;
	const auto pressure = draw(0, played.rbegin()->first, fluid);
	view->value = 3;
	const auto heat = draw(0, played.rbegin()->first, fluid);
	check(pressure != last && heat != last && pressure != heat, "表示を変えると絵が変わる");
	view->value = 0;
	check(draw(0, played.rbegin()->first, fluid) == last, "表示を戻すと元の絵");

	// 流体化は素通し
	ID3D11Texture2D* const before = image(L"object");
	check(draw(1, kStart, nullptr) == last && image(L"object") == before, "流体化は素通し");

	g_state = EDIT_HANDLE::EDIT_STATE_SAVE;	 // 設定を続けて変えると短く待つので、書き出しにして、いつも最後まで計算させる
	test_sources(fluid);
	test_moves(fluid);
	g_state = EDIT_HANDLE::EDIT_STATE_EDIT;
	test_wait(fluid);
	// 時間の結果は、遅れて届いたり、測れなかったりするので、出るまで計算し直す
	const auto timed = [] { return logged({ "計算の時間", "320x180", "分割 1" }); };
	for (int i = 0; i < 40 && !timed(); i++) {
		clear_cache();
		for (int frame = kStart; frame <= kStart + 60; frame += 5) draw(0, frame, fluid);
	}
	check(timed(), "計算の時間のログ");

	auto* const button = item<FILTER_ITEM_BUTTON>(0, L"品質::キャッシュを消す");
	button->callback2(&g_edit, nullptr, L"流体化", button->name);
	check(logged({ "消すキャッシュはありません" }), "「流体化」には、まだキャッシュがない");
	item<FILTER_ITEM_BUTTON>(0, L"品質::事前計算")->callback2(&g_edit, nullptr, g_tables[0]->name, L"品質::事前計算");
	check(logged({ "事前計算", "まだ動きません" }), "ボタンのログ");
	check(g_log_errors == 0, "エラーのログがない");

	g_tables[0]->func_destroy(11, fluid);
	const size_t lines = g_log.size();
	g_clear_cache(&g_edit);
	check(g_log.size() == lines, "消えた効果のキャッシュには触らない");
	load<void (*)()>(dll, "UninitializePlugin")();
	FreeLibrary(dll);
	return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
	SetConsoleOutputCP(CP_UTF8);
	const bool ran = argc > 1 && run(argv[1]);
	if (!ran || g_failed || (argc > 2 && std::wcscmp(argv[2], L"--log") == 0))
		for (const auto& line : g_log) std::printf("%s\n", line.c_str());
	std::printf("%d ok, %d failed\n", g_passed, g_failed);
	return ran && g_failed == 0 ? 0 : 1;
}

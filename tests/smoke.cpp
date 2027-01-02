// 偽の本体でプラグイン（DLL）を読み込み、登録と描画が落ちずに動くかを見る
// 本物の AviUtl2 の動きを確かめる物ではない。GPUはソフトウェアの WARP を使う
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <string>
#include <utility>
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
void* g_fluidize = nullptr;	 // 「流体化」のデータ（試している間だけ）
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
int g_item_writes = 0;	// ボタンから書かれた値の数
int g_alias_reads = 0;	// 設定の文字列を読まれた数
bool g_same_scene = false;	// 前に描いた物と、同じ1回の描画の中か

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

//----------------------------------------------------------------------
// 別のレイヤーの物

struct FakeEffect {
	std::string name;
	int type = 0;
	std::vector<std::pair<std::string, std::string>> items;	 // 値
	std::map<std::string, std::map<int, double>> moves;		 // 移動を付けた項目
	bool enabled = true;
};
// 絵は、塗りつぶした四角。大きさと色は、入力のエフェクトから決まる
struct FakeObject {
	int64_t id = 0;
	int layer = 0, start = 0, end = 0;
	std::vector<FakeEffect> effects;
	std::function<OBJECT_IMAGE_PARAM(int)> pose;  // シーンのフレーム → 位置
	bool joins = true;							  // グループ制御の対象になるか
};
std::vector<FakeObject> g_objects;
std::function<OBJECT_IMAGE_PARAM(int)> g_own_pose;	// 「流体化」を掛けた物の、シーンのフレーム → 位置
int g_executed = 0;		 // exec_effect で入力を作った数
int g_brightness = 255;	 // 「謎の入力」の色。設定に出ない変化
bool g_wrong_remake = false;  // exec_effect が、本物と違う絵を作る
double g_video_offset = 0.0;  // 本物の動画の、コマの丸め方（切り捨てる前に足す、コマの数）
float g_video_shade = 0.0f;	  // 本物の動画と、キャッシュから読んだ動画の、色の丸めの違い
float g_shape_shade = 0.0f;	  // 本物の図形と、exec_effect で作った図形の、色の丸めの違い
float g_remake_shade = 0.0f;  // exec_effect で作るたびの、色の丸めの違い
constexpr int kVideoRate = 30, kVideoFrames = 90;

FakeObject* fake(OBJECT_HANDLE object) {
	for (auto& o : g_objects)
		if (&o == object) return &o;
	return nullptr;
}
FakeEffect* fake_effect(EFFECT_HANDLE effect) {
	for (auto& o : g_objects)
		for (auto& e : o.effects)
			if (&e == effect) return &e;
	return nullptr;
}
// 「流体」と「流体化」の、どちらの設定か（g_tables の番号）
int table_of(EFFECT_HANDLE effect) {
	const FakeEffect* const f = fake_effect(effect);
	return effect == &g_tables[1] || (f && f->name == "流体化") ? 1 : 0;
}
FakeObject* fake_at(int layer, int frame) {
	for (auto& o : g_objects)
		if (o.layer == layer && frame >= o.start && frame <= o.end) return &o;
	return nullptr;
}
int now_frame() { return g_object.frame_s + g_object.frame; }

std::string fake_alias(const FakeObject& o) {
	std::string out = "[Object]\r\nframe=" + std::to_string(o.start) + "," + std::to_string(o.end) + "\r\n";
	for (size_t i = 0; i < o.effects.size(); i++) {
		const FakeEffect& e = o.effects[i];
		out += "[Object." + std::to_string(i) + "]\r\neffect.name=" + e.name + "\r\n";
		for (const auto& [key, value] : e.items) {
			out += key + "=";
			const auto move = e.moves.find(key);
			if (move == e.moves.end()) out += value;
			else {
				for (const auto& [frame, v] : move->second) out += std::to_string(v) + ",";
				out += "直線移動,0";
			}
			out += "\r\n";
		}
	}
	return out;
}

// 動画の、時刻 t の色
float video_color(double t) { return static_cast<float>(std::floor(t * kVideoRate) + 1.0) / (kVideoFrames + 1); }

// 入力の絵。item は、項目の値を返す
ComPtr<ID3D11Texture2D> input_image(const std::string& name, const std::function<double(const char*)>& value, float shade = 0.0f) {
	const int size = std::max(static_cast<int>(value("サイズ")), 1);
	const float bright = (name == "謎の入力" ? static_cast<float>(g_brightness) / 255.0f : 1.0f) - shade;
	return create_image(size, size, { { bright, 0.0f, 0.0f, bright } });
}

// 本体が描いたときの絵
ComPtr<ID3D11Texture2D> real_image(const FakeObject& o, int frame) {
	const FakeEffect& input = o.effects.front();
	if (input.name == "動画ファイル") {
		const float v = video_color(std::atof(input.items[1].second.c_str()) + static_cast<double>(frame - o.start) / kFps + g_video_offset / kVideoRate) + g_video_shade;
		return create_image(40, 40, { { v, v, v, 1.0f } });
	}
	return input_image(input.name, [&](const char* key) {
		if (const auto move = input.moves.find(key); move != input.moves.end()) return moved(move->second, frame);
		for (const auto& [k, v] : input.items)
			if (k == key) return std::atof(v.c_str());
		return 0.0;
	}, g_shape_shade);
}

void setup_layers() {
	auto& e = g_edit;
	e.find_object = [](int layer, int frame) -> OBJECT_HANDLE {
		FakeObject* found = nullptr;
		for (auto& o : g_objects)
			if (o.layer == layer && o.end >= frame && (!found || o.start < found->start)) found = &o;
		return found;
	};
	e.get_object_id = [](OBJECT_HANDLE object) { return fake(object)->id; };
	e.get_object_layer_frame = [](OBJECT_HANDLE object) {
		const FakeObject* const o = fake(object);
		return o ? OBJECT_LAYER_FRAME{ o->layer, o->start, o->end } : OBJECT_LAYER_FRAME{ 2, kStart, kEnd };
	};
	e.get_object_alias = [](OBJECT_HANDLE object) -> LPCSTR {
		static std::string text;
		g_alias_reads++;
		text = fake_alias(*fake(object));
		return text.c_str();
	};
	e.get_effect_handle = [](OBJECT_HANDLE object, int index) -> EFFECT_HANDLE {
		auto& list = fake(object)->effects;
		return index < static_cast<int>(list.size()) ? &list[static_cast<size_t>(index)] : nullptr;
	};
	e.get_effect_name = [](EFFECT_HANDLE effect) -> LPCWSTR {
		static std::wstring name;
		const std::string& s = fake_effect(effect)->name;
		name.assign(s.size() + 1, L'\0');
		MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, name.data(), static_cast<int>(name.size()));
		return name.c_str();
	};
	e.get_effect_enable = [](EFFECT_HANDLE effect) { return fake_effect(effect)->enabled; };
	e.get_effect_type_flag = [](EFFECT_HANDLE effect, int* type, int* flag) {
		*type = fake_effect(effect)->type;
		*flag = EDIT_HANDLE::EFFECT_FLAG_VIDEO;
		return true;
	};
	e.count_object_effect = [](OBJECT_HANDLE object, LPCWSTR name) {
		const auto& list = fake(object)->effects;
		return static_cast<int>(std::count_if(list.begin(), list.end(), [&](const FakeEffect& f) { return f.name == narrow(name); }));
	};
	e.get_object_flag = [](OBJECT_HANDLE object, OBJECT_FLAG_TYPE type) {
		check(type == OBJECT_FLAG_TYPE::ENABLE_GROUP, "聞くのは、グループ制御の対象かだけ");
		return !fake(object) || fake(object)->joins;
	};
	e.get_layer_enable = [](int) { return true; };
	auto& v = g_video;
	const auto frame_at = [](double offset) { return now_frame() + static_cast<int>(std::lround(offset * kFps)); };
	static const auto at = frame_at;
	v.get_image_object = [](int layer, double offset) -> OBJECT_HANDLE { return fake_at(layer, at(offset)); };
	v.get_output_image_param = [](OBJECT_HANDLE object, double offset, OBJECT_IMAGE_PARAM* param, int) {
		*param = (object ? fake(object)->pose : g_own_pose)(at(offset));
		return true;
	};
	v.copy_image_resource = [](LPCWSTR to, LPCWSTR from) {
		int layer = 0;
		if (std::swscanf(from, L"layer:%d+", &layer) != 1) return false;
		const FakeObject* const o = fake_at(layer, now_frame());
		if (o) g_images[to] = real_image(*o, now_frame());
		return o != nullptr;
	};
	v.get_image_resource_texture2d = [](LPCWSTR name) { return image(name); };
	v.release_image_resource = [](LPCWSTR name) { return g_images.erase(name) != 0; };
	v.exec_effect = [](LPCWSTR name, EFFECT_ITEM_PARAM* params, int count, LPCWSTR resource) {
		g_param.x += 100.0f;  // 今のオブジェクトの位置を書きかえる（ヘッダー）
		if (narrow(name) == "ぼかし") return true;
		g_executed++;
		g_images[resource] = input_image(narrow(name), [&](const char* key) {
			for (int i = 0; i < count; i++)
				if (narrow(params[i].name) == key) return std::atof(params[i].value) * (g_wrong_remake ? 0.0 : 1.0);
			return 0.0;
		}, g_executed % 2 ? g_remake_shade : 0.0f);
		return true;
	};
	v.set_image_resource_data = [](LPCWSTR resource, const void* buffer, int, int, int, INPUT_PIXEL_FORMAT) {
		const float c = *static_cast<const float*>(buffer);
		g_executed++;
		g_images[resource] = create_image(40, 40, { { c, c, c, 1.0f } });
		return true;
	};
}

// メディアファイルのキャッシュ。絵の代わりに、色の数1つを渡す
void setup_cache(CACHE_HANDLE& cache) {
	cache.get_video_file_info = [](LPCWSTR, VIDEO_INFO* info, int) {
		*info = { static_cast<double>(kVideoFrames) / kVideoRate, kVideoFrames, 1, 40, 40, kVideoRate, 1 };
		return true;
	};
	cache.get_video_file_cache_by_time = [](LPCWSTR, int, double time) -> CACHE_FILE_IMAGE {
		static float color = 0.0f;
		color = video_color(time);
		return { {}, &color, 40, 40, 160, INPUT_PIXEL_FORMAT::RGBA };
	};
}

// 頼まれた、シーンのレンダリング
struct Rendering {
	int frame;
	void* param;
	void (*done)(void*, int, const void*, int, int, int);
};
std::deque<Rendering> g_renderings;

void setup_edit() {
	auto& e = g_edit;
	e.get_effect_item_value = [](EFFECT_HANDLE effect, LPCWSTR name) -> LPCSTR {
		static std::string text;
		const auto move = g_moves.find(name);
		text = "";
		const auto* const any = item<FILTER_ITEM_TRACK>(table_of(effect), name);
		const std::wstring type = any->type;
		if (type == L"select") {
			const auto* const select = reinterpret_cast<const FILTER_ITEM_SELECT*>(any);
			for (const auto* i = select->list; i->name; i++)
				if (i->value == select->value) text = narrow(i->name);
			return text.c_str();
		}
		if (type == L"color2") {
			char hex[8];
			std::snprintf(hex, sizeof(hex), "%06x", static_cast<unsigned>(reinterpret_cast<const FILTER_ITEM_COLOR*>(any)->value.code) & 0xffffffu);
			return (text = hex).c_str();
		}
		if (type == L"check") return (text = reinterpret_cast<const FILTER_ITEM_CHECK*>(any)->value ? "1" : "0").c_str();
		if (move == g_moves.end()) return (text = std::to_string(item<FILTER_ITEM_TRACK>(table_of(effect), name)->value)).c_str();
		for (const auto& [frame, value] : move->second) text += std::to_string(value) + ",";
		return (text += "直線移動,0").c_str();
	};
	// 保存される形の文字列を、値に戻す。移動のある項目に書くと、本物は落ちる
	e.set_effect_item_value = [](EFFECT_HANDLE effect, LPCWSTR name, LPCSTR value) {
		check(!g_moves.contains(name), "移動のある項目に書いた：" + narrow(name));
		auto* const any = item<FILTER_ITEM_TRACK>(table_of(effect), name);
		const std::wstring type = any->type;
		g_item_writes++;
		if (type == L"track2") any->value = std::atof(value);
		else if (type == L"check") reinterpret_cast<FILTER_ITEM_CHECK*>(any)->value = *value == '1';
		else if (type == L"color2") reinterpret_cast<FILTER_ITEM_COLOR*>(any)->value = PIXEL_RGBA::FROM_CODE(static_cast<int>(std::strtol(value, nullptr, 16)));
		else {
			auto* const select = reinterpret_cast<FILTER_ITEM_SELECT*>(any);
			const auto* i = select->list;
			while (i->name && narrow(i->name) != value) i++;
			check(i->name != nullptr, "選択肢にない：" + std::string(value));
			if (i->name) select->value = i->value;
		}
		return true;
	};
	e.get_effect_track_value = [](EFFECT_HANDLE effect, LPCWSTR name, double frame, double* value) {
		if (const FakeEffect* const f = fake_effect(effect); f && table_of(effect) == 0) {
			const auto move = f->moves.find(narrow(name));
			if (move != f->moves.end()) {
				*value = moved(move->second, frame);
				return true;
			}
			const auto i = std::find_if(f->items.begin(), f->items.end(), [&](const auto& pair) { return pair.first == narrow(name); });
			if (i != f->items.end()) *value = std::atof(i->second.c_str());
			return i != f->items.end();
		}
		const auto move = g_moves.find(name);
		*value = move == g_moves.end() ? item<FILTER_ITEM_TRACK>(table_of(effect), name)->value : moved(move->second, frame);
		g_track_reads++;
		return true;
	};
	// 中間点は、どの項目でも同じ位置にある
	e.get_object_section_num = [](OBJECT_HANDLE object) { return fake(object) ? 1 : g_moves.empty() ? 1 : static_cast<int>(g_moves.begin()->second.size()) - 1; };
	e.get_object_section_frame = [](OBJECT_HANDLE object, int section) { return fake(object) ? fake(object)->start : g_moves.empty() ? kStart : std::next(g_moves.begin()->second.begin(), section)->first; };
	e.get_focus_object_section = [] { return g_focus; };
	e.find_effect = [](OBJECT_HANDLE, LPCWSTR name) -> EFFECT_HANDLE { return std::wcscmp(name, L"流体") == 0 ? &g_tables[0] : g_fluidize ? &g_tables[1] : nullptr; };
	e.get_effect_id = [](EFFECT_HANDLE effect) -> int64_t { return 11 + table_of(effect); };
	g_info.layer = 2;
	g_info.frame = 77;
	e.info = &g_info;
	e.set_cursor_layer_frame = [](int layer, int frame) { g_redraws += layer == 2 && frame == 77 ? 1 : 100; };
	g_handle.get_edit_state = [] { return g_state; };
	g_handle.rendering_scene_video = [](int frame, void* param, void (*done)(void*, int, const void*, int, int, int)) {
		if (g_state == EDIT_HANDLE::EDIT_STATE_SAVE) return false;
		g_renderings.push_back({ frame, param, done });
		return true;
	};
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
	if (!g_same_scene) g_scene.rendering_id++;
	g_object.effect_id = 11 + table;
	g_object.frame_s = kStart;
	g_object.frame_e = kEnd;
	g_object.frame = scene_frame - kStart;
	g_object.frame_total = kEnd - kStart + 1;
	g_object.effect_handle = &g_tables[table];
	g_object.handle = &g_object;
	if (table == 1 && !g_objects.empty()) {	 // 「流体化」の付いた物
		g_object.handle = &g_objects.front();
		g_object.effect_handle = &g_objects.front().effects.back();
	}
	g_object.width = kWidth;
	g_object.height = kHeight;
	g_param.sx = g_param.sy = g_param.sz = g_param.alpha = 1.0f;
	g_video.userdata = userdata;
	for (const auto& [name, points] : g_moves) item<FILTER_ITEM_TRACK>(table, name.c_str())->value = moved(points, scene_frame);
	g_anchors.clear();
	g_lines = 0;
	check(g_tables[table]->func_proc_video(&g_video), "描けた");
	return values(image(L"object"));
}

// 「キャッシュを消す」を押し、ログに出た「計算した数」を返す
int clear_cache(int table = 0) {
	auto* const button = item<FILTER_ITEM_BUTTON>(table, L"品質::キャッシュを消す");
	button->callback2(&g_edit, nullptr, g_tables[table]->name, button->name);
	if (!g_log.empty() && g_log.back().find("消すキャッシュはありません") != std::string::npos) return 0;	 // まだ描いていない
	const std::string key = "計算した数 ";
	const size_t at = g_log.back().find(key);
	check(at != std::string::npos, "キャッシュを消すボタンのログ");
	check(g_log.back().find("違った数 0") != std::string::npos, "計算し直しても同じ結果");
	const int computed = at == std::string::npos ? 0 : std::atoi(g_log.back().c_str() + at + key.size());
	check((computed > 0) == (g_log.back().find("計算の時間は平均") != std::string::npos), "「キャッシュを消す」のログに、計算の時間も出す");
	return computed;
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

// プリセットの「適用」
void test_presets(void* fluid) {
	constexpr int kFrame = kStart + 20;
	auto* const preset = item<FILTER_ITEM_SELECT>(0, L"プリセット::プリセット");
	auto* const button = item<FILTER_ITEM_BUTTON>(0, L"プリセット::適用");
	const auto apply = [&](int id) {
		preset->value = id;
		button->callback2(&g_edit, &g_object, g_tables[0]->name, button->name);
	};
	const auto values = [] {
		std::map<std::wstring, std::string> all;
		for (void** p = g_tables[0]->items; *p; p++) {
			const auto* const i = static_cast<FILTER_ITEM_TRACK*>(*p);
			const std::wstring type = i->type;
			if ((type == L"track2" || type == L"select" || type == L"check" || type == L"color2") && std::wcscmp(i->name, L"プリセット::プリセット") != 0) all[i->name] = g_edit.get_effect_item_value(&g_tables[0], i->name);
		}
		return all;
	};
	// この画面は小さいので、発生源を見える所に置いてから描く
	const auto picture = [&] {
		auto *const x = item<FILTER_ITEM_TRACK>(0, L"発生源1::X"), *const y = item<FILTER_ITEM_TRACK>(0, L"発生源1::Y");
		const double old_x = std::exchange(x->value, 0.0), old_y = std::exchange(y->value, 0.0);
		const auto pixels = draw(0, kFrame, fluid);
		x->value = old_x, y->value = old_y;
		return pixels;
	};
	apply(0);
	const auto initial = values();
	std::vector<std::vector<float>> images = { picture() };
	for (const int id : { 1, 4, 5 }) {
		apply(id);
		check(g_log.back().find("を適用した") != std::string::npos && g_log.back().find("変えられなかった項目 0") != std::string::npos, "プリセットのログ " + std::to_string(id));
		const auto now = values();
		check(now != initial, "項目が変わる " + std::to_string(id));
		images.push_back(picture());
		for (size_t i = 0; i + 1 < images.size(); i++) check(images[i] != images.back(), "ほかのプリセットと違う絵 " + std::to_string(id));
		// どれから移っても、同じ値になる
		apply(5), apply(1), apply(id);
		check(values() == now, "前のプリセットが残らない " + std::to_string(id));
	}
	apply(0);
	check(values() == initial, "「煙」で、初期値に戻る");
	const int writes = g_item_writes;
	apply(0);
	check(g_item_writes == writes, "同じ値は書かない");
	apply(2);
	check(g_item_writes == writes && g_log.back().find("まだ作っていません") != std::string::npos, "まだないプリセット");
	// 中間点のある項目には書かない
	g_moves[L"発生源1::Y"] = { { kStart, 10.0 }, { kEnd, 20.0 } };
	apply(4);
	check(g_log.back().find("発生源1::Y") != std::string::npos && item<FILTER_ITEM_SELECT>(0, L"種類")->value == 2, "中間点のある項目だけを残す");
	g_moves.clear();
	apply(0);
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

// 見た目だけの項目。どれを変えても絵が変わり、流れは計算し直さない
void test_looks(void* fluid) {
	constexpr int kFrame = kStart + 20;
	const auto track = [](const wchar_t* name) { return item<FILTER_ITEM_TRACK>(0, name); };
	const auto first = draw(0, kFrame, fluid);
	const int before = clear_cache();
	const auto again = draw(0, kFrame, fluid);
	check(again == first, "計算し直しても同じ絵");
	const auto differs = [&](const std::vector<float>& from, const std::string& name) {
		const auto now = draw(0, kFrame, fluid);
		check(now != from, "絵が変わる：" + name);
		return now;
	};
	const auto try_track = [&](const wchar_t* name, double value, const std::vector<float>& from) {
		auto* const t = track(name);
		const double old = std::exchange(t->value, value);
		differs(from, narrow(name));
		t->value = old;
	};
	for (const auto& [name, value] : { std::pair(L"濃さ", 50.0), std::pair(L"光と影::コントラスト", 200.0), std::pair(L"光と影::縁の柔らかさ", 0.0), std::pair(L"光と影::縁の柔らかさ", 100.0), std::pair(L"光と影::影の濃さ", 0.0),
									   std::pair(L"光と影::ライトの向き", 90.0), std::pair(L"光と影::ライトの強さ", 200.0), std::pair(L"光と影::立体感", 100.0), std::pair(L"仕上げ::露出", 2.0), std::pair(L"仕上げ::光のにじみ", 100.0) })
		try_track(name, value, first);
	for (const wchar_t* name : { L"発生源1::色", L"光と影::影の色", L"光と影::ライトの色" }) {
		auto* const color = item<FILTER_ITEM_COLOR>(0, name);
		const auto old = std::exchange(color->value, FILTER_ITEM_COLOR::VALUE(PIXEL_RGBA::FROM_CODE(0xff4020)));
		differs(first, narrow(name));
		color->value = old;
	}
	track(L"仕上げ::光のにじみ")->value = 100.0;
	const auto glowing = draw(0, kFrame, fluid);
	try_track(L"仕上げ::にじみの広さ", 10.0, glowing);
	track(L"仕上げ::光のにじみ")->value = 0.0;

	// 塗り方とグラデーション
	auto* const paint = item<FILTER_ITEM_SELECT>(0, L"色::塗り方");
	auto* const gradient = item<FILTER_ITEM_COLOR_LIST<8>>(0, L"色::グラデーション");
	try_track(L"色::幅", 50.0, {});
	check(draw(0, kFrame, fluid) == first, "「発生源の色」では、「幅」は効かない");
	std::vector<std::vector<float>> painted = { first };
	for (int i = 1; i <= 3; i++) {
		paint->value = i;
		painted.push_back(differs(painted.back(), "塗り方 " + std::to_string(i)));
	}
	check(painted[1] != painted[3], "濃さと速さは、違う塗り方");
	paint->value = 1;
	try_track(L"色::幅", 50.0, painted[1]);
	const auto old = gradient->value[2];
	gradient->value[2].color = PIXEL_RGBA::FROM_CODE(0x00ff00);
	differs(painted[1], "グラデーションの色");
	std::swap(gradient->value[0], gradient->value[2]);	// 位置の順に並んでいなくても、同じ
	const auto swapped = draw(0, kFrame, fluid);
	std::swap(gradient->value[0], gradient->value[2]);
	check(swapped == draw(0, kFrame, fluid), "グラデーションの並び順");
	gradient->value[2] = old;
	gradient->num = 0;
	check(draw(0, kFrame, fluid) == first, "色が1つもなければ、発生源の色");
	gradient->num = 3;
	paint->value = 0;
	check(draw(0, kFrame, fluid) == first, "戻せば元の絵");

	// インクと絵の具。光と影は効かず、「インク」の項目が効く
	auto* const kind = item<FILTER_ITEM_SELECT>(0, L"種類");
	for (const auto& [value, name] : { std::pair(2, "インク"), std::pair(3, "絵の具") }) {
		kind->value = value;
		const auto wet = differs(first, name);
		for (const wchar_t* part : { L"インク::吸収", L"インク::にじみ", L"インク::縁のたまり" }) try_track(part, 100.0 - track(part)->value * 0.5, wet);
		const double old_shadow = std::exchange(track(L"光と影::影の濃さ")->value, 0.0);
		check(draw(0, kFrame, fluid) == wet, std::string("光と影は効かない：") + name);
		track(L"光と影::影の濃さ")->value = old_shadow;
	}
	kind->value = 0;
	check(draw(0, kFrame, fluid) == first, "煙に戻せば元の絵");
	check(clear_cache() - before == 60 + 20, "見た目だけの項目では、計算し直さない");
	check(g_log.back().find("描く時間は平均") != std::string::npos, "「キャッシュを消す」のログに、絵を描く時間も出す");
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

	// 「レイヤー」が「なし」なら、何も出さない
	select(L"発生源の数", 1);
	select(L"発生源1::種類", 5);
	const auto none = draw(0, kFrame, fluid);
	check(g_anchors.empty() && std::all_of(none.begin(), none.end(), [](float v) { return v == 0.0f; }), "「レイヤー」が「なし」なら、何も出さない");
	select(L"発生源1::種類", 0);
	track(L"発生源1::X")->value = 0.0;
	track(L"発生源1::Y")->value = 50.0;
	track(L"発生源1::ムラ")->value = 30.0;
	check(draw(0, kFrame, fluid) == first, "元の設定に戻せば、元の絵");
}

bool has_band(const std::vector<float>& a) { return a[a.size() - 1] == 1.0f && a[a.size() - static_cast<size_t>(kWidth) * 4 + 3] == 1.0f; }

// 別のレイヤーの物を発生源にする
constexpr int kLayer = 6;
const FakeEffect kOutput{ "標準描画", EDIT_HANDLE::EFFECT_TYPE_OUTPUT, { { "X", "0.00" } }, {}, true };
const FakeEffect kShape{ "図形", EDIT_HANDLE::EFFECT_TYPE_INPUT, { { "図形の種類", "四角形" }, { "サイズ", "40" } }, {}, true };

const FakeEffect kVideo{ "動画ファイル", EDIT_HANDLE::EFFECT_TYPE_INPUT, { { "ファイル", "C:\\a.mp4" }, { "再生位置", "0.500" }, { "再生速度", "100.00" }, { "トラック", "0" }, { "ループ再生", "0" } }, {}, true };

OBJECT_IMAGE_PARAM place(float x, float y) {
	OBJECT_IMAGE_PARAM p{};
	p.x = x;
	p.y = y;
	p.sx = p.sy = p.sz = p.alpha = 1.0f;
	return p;
}

// 設定を変えた直後は短く待つので、描き終わるまで描く
std::vector<float> finish(int frame, void* fluid) {
	auto pixels = draw(0, frame, fluid);
	for (int i = 0; i < 200 && has_band(pixels); i++) pixels = draw(0, frame, fluid);
	return pixels;
}
// 別に作った物で、始まりから順に描く
std::vector<float> in_order(int last) {
	void* other = g_tables[0]->func_create(42);
	std::vector<float> pixels;
	for (int frame = kStart; frame <= last; frame++) pixels = draw(0, frame, other);
	g_tables[0]->func_destroy(42, other);
	return pixels;
}

void use_layer(bool on) {
	g_objects.clear();
	item<FILTER_ITEM_SELECT>(0, L"発生源1::種類")->value = on ? 5 : 0;
	item<FILTER_ITEM_TRACK>(0, L"発生源1::レイヤー")->value = kLayer + 1;
	item<FILTER_ITEM_TRACK>(0, L"発生源1::ぼかし")->value = on ? 4.0 : 20.0;
	// 煙を、出た所の近くに残す（位置を画素で見るため）
	item<FILTER_ITEM_TRACK>(0, L"上がる力")->value = on ? 50.0 : 100.0;
	item<FILTER_ITEM_TRACK>(0, L"渦")->value = on ? 0.0 : 20.0;
	item<FILTER_ITEM_TRACK>(0, L"乱れ")->value = on ? 0.0 : 15.0;
}

void test_layers(void* fluid) {
	constexpr int kFrame = kStart + 30;
	const auto alpha = [](const std::vector<float>& pixels, double x, double y) { return pixels[(static_cast<size_t>(kHeight / 2 + y) * kWidth + static_cast<size_t>(kWidth / 2 + x)) * 4 + 3]; };
	const auto fresh = [&](int frame) {
		void* other = g_tables[0]->func_create(41);
		auto pixels = draw(0, frame, other);
		g_tables[0]->func_destroy(41, other);
		return pixels;
	};
	auto* const channel = item<FILTER_ITEM_SELECT>(0, L"発生源1::使う値");
	const FakeEffect blur{ "ぼかし", EDIT_HANDLE::EFFECT_TYPE_FILTER, { { "範囲", "5" } }, {}, true };
	use_layer(true);

	// 形の変わらない図形。動いた跡から煙が出る。「流体」より後に始まる物も、終わった物も使う
	const auto slide = [=](int frame) { return place(-100.0f + 2.0f * static_cast<float>(frame - kStart), 40.0f); };
	g_objects = { { 1, kLayer, kStart + 10, kStart + 24, { kShape, blur, kOutput }, slide }, { 2, kLayer, kStart + 40, kStart + 60, { kShape, kOutput }, slide } };
	const auto moving = finish(kFrame, fluid);
	check(logged({ "レイヤー7", "今の絵と同じ" }) && !has_band(moving), "図形は、今の絵を過去にも使う");
	check(alpha(moving, -60, 0) > 0.3f && alpha(moving, 0, 0) == 0.0f, "終わった物の、過去の位置から煙が出ている");
	check(moving == fresh(kFrame) && moving == in_order(kFrame), "頭からでも途中からでも同じ絵");
	check(g_param.x == 0.0f, "描いている物の位置を変えない");
	g_objects[0].effects.back().items[0].second = "5.00";
	g_objects[0].pose = [=](int frame) { return place(slide(frame).x, -40.0f); };
	const auto lifted = finish(kFrame, fluid);
	check(alpha(lifted, -60, -80) > 0.3f && alpha(lifted, -60, 0) == 0.0f && lifted == fresh(kFrame), "相手を動かすと、過去の位置も変わる");
	g_objects[0].pose = slide;	// グループ制御のように、設定の文字列に出ない変化
	check(finish(kFrame, fluid) == moving, "文字列に出ない動きも見つける");

	// 大きさに移動のある図形。その時の値で作り直す
	g_executed = 0;
	g_objects = { { 3, kLayer, kStart, kEnd, { kShape, blur, kOutput }, [=](int) { return place(0.0f, 0.0f); } } };
	g_objects[0].effects[0].moves["サイズ"] = { { kStart, 10.0 }, { kEnd, 129.0 } };
	const auto growing = finish(kFrame, fluid);
	check(logged({ "レイヤー7", "設定から作り直す" }) && !has_band(growing) && g_executed == 30 + 1, "過去の絵を作り直す：" + std::to_string(g_executed));
	check(growing == fresh(kFrame) && growing == in_order(kFrame), "作り直した絵でも、順に描いたのと同じ");
	check(finish(kFrame - 20, fluid) != growing && finish(kFrame, fluid) == growing, "戻っても同じ絵");

	// 動画。コマの丸め方は、本物と比べて選ぶ
	channel->value = 1;	 // 輝度
	for (const double offset : { 0.1, 0.6, -0.1 }) {
		g_video_offset = offset;
		g_objects = { { 4, kLayer, kStart, kEnd, { kVideo, kOutput }, [=](int) { return place(0.0f, 0.0f); } } };
		finish(kFrame, fluid);
		finish(kFrame + 1, fluid);	 // 1枚では、どの丸め方か決まらないことがある
		const auto jumped = finish(kFrame, fluid);
		check(!has_band(jumped) && jumped == in_order(kFrame), "動画の過去の絵：" + std::to_string(offset));
		g_clear_cache(&g_edit);
		g_objects.clear();
		draw(0, kFrame, fluid);
	}
	channel->value = 2;	 // 色
	g_objects = { { 5, kLayer, kStart, kEnd, { kShape, kOutput }, [=](int) { return place(0.0f, 0.0f); } } };
	const auto red = finish(kFrame, fluid);
	const size_t middle = (static_cast<size_t>(kHeight / 2) * kWidth + kWidth / 2) * 4;
	check(red[middle] > 0.5f && red[middle + 1] < 0.01f && red == in_order(kFrame), "絵の色の煙");
	channel->value = 0;
	use_layer(false);
}

// 障害物：円・四角・レイヤー、アンカー、確認表示
void test_obstacles(void* fluid) {
	constexpr int kFrame = kStart + 20, kFirst = 4 * 4;	 // アンカーの番号は、発生源4つの後ろ
	const auto track = [](const std::wstring& name) { return item<FILTER_ITEM_TRACK>(0, name.c_str()); };
	const auto select = [](const std::wstring& name, int value) { item<FILTER_ITEM_SELECT>(0, name.c_str())->value = value; };
	const auto at = [](const std::vector<float>& pixels, double x, double y, int color = 3) { return pixels[(static_cast<size_t>(kHeight / 2 + y) * kWidth + static_cast<size_t>(kWidth / 2 + x)) * 4 + static_cast<size_t>(color)]; };
	const auto fresh = [&](int frame) {
		void* other = g_tables[0]->func_create(51);
		auto pixels = draw(0, frame, other);
		g_tables[0]->func_destroy(51, other);
		return pixels;
	};
	const auto view = [&](int choice) {
		select(L"表示", choice);
		auto pixels = finish(kFrame, fluid);
		select(L"表示", 0);
		return pixels;
	};

	FILTER_ITEM_TRACK* const preroll = track(L"始まる前");
	const double before_preroll = preroll->value;
	preroll->value = 0.2;  // 速く終わるように
	const auto plain = finish(kFrame, fluid);
	check(at(plain, 0, 0) > 0.5f, "障害物がなければ、真ん中を煙が通る");
	const int before = clear_cache();
	finish(kFrame, fluid);
	track(L"障害物1::X")->value = 50.0;
	select(L"障害物1::種類", 2);
	track(L"障害物1::X")->value = 0.0;
	check(finish(kFrame, fluid) == plain && clear_cache() - before == 12 + 20, "数が0なら、障害物の項目では計算し直さない");

	// 円
	select(L"障害物::数", 1);
	select(L"障害物1::種類", 1);
	track(L"障害物1::大きさ")->value = 50.0;
	const auto round = finish(kFrame, fluid);
	check(g_anchors.size() == 3 && g_anchors.count(kFirst) && g_anchors[kFirst].x == 0.0f && g_anchors[kFirst].y == 0.0f, "円のアンカー：" + std::to_string(g_anchors.size()));
	check(at(round, 0, 0) == 0.0f && round != plain && round == in_order(kFrame), "円の中に煙が入らない");
	drag(kFirst, 40.0f, -10.0f);
	check(track(L"障害物1::X")->value == 40.0 && track(L"障害物1::Y")->value == -10.0 && track(L"発生源1::X")->value == 0.0, "ドラッグで円が動く");
	const auto aside = finish(kFrame, fluid);
	check(at(aside, 40, -10) == 0.0f && aside != round, "動かした円をよける");
	const auto shown = view(4);
	check(at(shown, 40, -10) != at(shown, -100, -10) || at(shown, 40, -10, 0) != at(shown, -100, -10, 0), "確認表示の「障害物」");
	track(L"障害物1::X")->value = track(L"障害物1::Y")->value = 0.0;
	track(L"障害物1::すべり")->value = 0.0;
	const auto rough = finish(kFrame, fluid);
	check(rough != round, "「すべり」で絵が変わる");
	track(L"障害物1::すべり")->value = 100.0;
	check(finish(kFrame, fluid) == round, "戻せば元の絵");

	// 動く円
	g_moves[L"障害物1::X"] = { { kStart, -60.0 }, { kEnd, 60.0 } };
	const auto moving = finish(kFrame, fluid);
	check(moving != round && moving == in_order(kFrame) && g_anchors[kFirst].x > -60.0f && g_anchors[kFirst].x < 0.0f, "移動で動く円と、そのアンカー");
	g_moves.clear();
	track(L"障害物1::X")->value = 0.0;

	// 四角
	select(L"障害物1::種類", 2);
	track(L"障害物1::幅")->value = 80.0;
	track(L"障害物1::高さ")->value = 20.0;
	const auto wide = finish(kFrame, fluid);
	check(g_anchors.size() == 4 && g_anchors[kFirst + 3].flag == ANCHOR_HANDLE::FLAG_SMALL_POINT && g_anchors[kFirst + 3].x == 40.0f && at(wide, 30, 0) == 0.0f, "四角と、角度のアンカー");
	drag(kFirst + 3, 0.0f, 50.0f);
	check(std::abs(track(L"障害物1::角度")->value - 90.0) < 0.01, "ドラッグで四角が回る");
	const auto tall = finish(kFrame, fluid);
	check(at(tall, 0, 30) == 0.0f && tall != wide, "回した四角");

	// レイヤー。発生源と違い、煙が出ていない間も過去の絵が要る
	select(L"障害物1::種類", 0);
	track(L"障害物1::レイヤー")->value = kLayer + 1;
	g_objects.clear();
	check(at(finish(kFrame, fluid), 0, 0) > 0.5f, "物がなければ、障害物もない");
	g_objects = { { 21, kLayer, kStart, kEnd, { kShape, kOutput }, [](int) { return place(0.0f, 0.0f); } } };
	const auto square = finish(kFrame, fluid);
	check(g_anchors.size() == 2 && !has_band(square) && at(square, 0, 0) == 0.0f && square == in_order(kFrame), "レイヤーの形をよける");
	g_objects[0].pose = [](int frame) { return place(-50.0f + static_cast<float>(frame - kStart), 0.0f); };
	const auto pushed = finish(kFrame, fluid);
	check(pushed != square && at(pushed, -30, 0) == 0.0f && pushed == fresh(kFrame), "レイヤーの動きに合わせて動く");
	g_objects[0].pose = [](int) { return place(0.0f, 40.0f); };
	item<FILTER_ITEM_CHECK>(0, L"障害物1::反転")->value = true;
	const auto inside = finish(kFrame, fluid);
	check(inside != square && at(inside, 0, 0) == 0.0f, "「反転」なら、絵の外が障害物");
	item<FILTER_ITEM_CHECK>(0, L"障害物1::反転")->value = false;
	const FakeEffect odd{ "謎の入力", EDIT_HANDLE::EFFECT_TYPE_INPUT, { { "サイズ", "40" } }, {}, true };
	g_objects = { { 22, kLayer, kStart, kEnd, { odd, kOutput }, [](int) { return place(0.0f, 0.0f); } } };
	g_log_errors = 0;
	check(has_band(draw(0, kFrame, fluid)) && logged({ "過去の絵が足りません" }) && g_log_errors == 1, "障害物の過去の絵が足りないときの帯");
	g_log_errors = 0;

	// 自分のレイヤーは使えない
	track(L"障害物1::レイヤー")->value = g_object.layer + 1;
	check(!has_band(finish(kFrame, fluid)), "自分のレイヤーは障害物にならない");

	// 4つとも使う
	select(L"障害物::数", 4);
	for (int k = 1; k <= 4; k++) {
		const std::wstring name = L"障害物" + std::to_wstring(k);
		select(name + L"::種類", 1);
		track(name + L"::大きさ")->value = 30.0;
		track(name + L"::X")->value = -75.0 + 30.0 * k;
	}
	const auto four = finish(kFrame, fluid);
	check(g_anchors.size() == 2 + 4 && at(four, -45, 0) == 0.0f && at(four, 45, 0) == 0.0f && four == fresh(kFrame), "障害物4つ");

	select(L"障害物::数", 0);
	g_objects.clear();
	check(finish(kFrame, fluid) == plain, "数を0に戻せば、元の絵");
	preroll->value = before_preroll;
}

// 渦・乱れ・風・重さ・粘り・速さなど
void test_motion(void* fluid) {
	constexpr int kFrame = kStart + 20;
	const auto track = [](const wchar_t* name) { return item<FILTER_ITEM_TRACK>(0, name); };
	FILTER_ITEM_TRACK* const preroll = track(L"始まる前");
	const double before_preroll = std::exchange(preroll->value, 0.2);  // 速く終わるように
	const auto plain = finish(kFrame, fluid);
	const auto computed = [] { return clear_cache(); };	 // ここまでに計算した数

	// どの項目も絵を変え、戻すと元の絵になる
	const std::pair<const wchar_t*, double> changes[] = { { L"渦", 80.0 }, { L"乱れ", 60.0 }, { L"速さ", 50.0 }, { L"動き::上の向き", 0.0 }, { L"動き::重さ", 80.0 }, { L"動き::風", 200.0 },
														  { L"動き::粘り", 50.0 }, { L"動き::広がり", 40.0 }, { L"動き::止まる時間", 0.5 }, { L"乱流::大きさ", 40.0 }, { L"乱流::変化", 500.0 },
														  { L"乱流::細かさ", 1.0 }, { L"乱流::シード", 7.0 } };
	for (const auto& [name, value] : changes) {
		const double usual = std::exchange(track(name)->value, value);
		check(finish(kFrame, fluid) != plain, "項目で絵が変わる：" + narrow(name));
		track(name)->value = usual;
	}
	auto* const inside = item<FILTER_ITEM_CHECK>(0, L"乱流::煙の中だけ");
	inside->value = false;
	check(finish(kFrame, fluid) != plain, "「煙の中だけ」で絵が変わる");
	inside->value = true;
	check(finish(kFrame, fluid) == plain, "戻せば元の絵");

	auto* const quality = item<FILTER_ITEM_SELECT>(0, L"品質::計算の質");
	quality->value = 1;
	const auto fine = finish(kFrame, fluid);
	check(fine != plain && fine == in_order(kFrame), "「高品質」で絵が変わる");
	quality->value = 0;
	check(finish(kFrame, fluid) == plain, "「標準」に戻せば元の絵");
	clear_cache();
	check(g_log.back().find("（標準）") != std::string::npos && g_log.back().find("（高品質）") != std::string::npos && g_log.back().find("障害物あり") == std::string::npos, "計算の時間は、計算の質ごとに出す");

	// 効かない項目では計算し直さない
	const double usual = std::exchange(track(L"乱れ")->value, 0.0);
	const auto calm = finish(kFrame, fluid);
	const int before = computed();
	finish(kFrame, fluid);
	track(L"乱流::大きさ")->value = 50.0;
	track(L"乱流::シード")->value = 3.0;
	track(L"動き::風の向き")->value = 90.0;
	check(finish(kFrame, fluid) == calm && computed() - before == 12 + 20, "乱れと風が0なら、その細かい項目では計算し直さない");
	track(L"乱流::大きさ")->value = 200.0;
	track(L"乱流::シード")->value = 0.0;
	track(L"動き::風の向き")->value = 0.0;
	track(L"乱れ")->value = usual;

	// 始まりのフレームは、速さを変えても同じ。0なら、その絵のまま止まる
	const auto start = finish(kStart, fluid);
	track(L"速さ")->value = 0.0;
	check(finish(kFrame, fluid) == start && start != plain, "速さが0なら、始まりの絵のまま");
	track(L"速さ")->value = 50.0;
	const auto slow = finish(kFrame, fluid);
	check(slow == in_order(kFrame) && finish(kStart, fluid) == start && finish(kFrame, fluid) == slow, "速さ50%でも、順に描いたのと同じ");
	track(L"速さ")->value = 100.0;

	// 中間点で変える。途中で止めて、また動かす
	g_moves[L"速さ"] = { { kStart, 100.0 }, { kStart + 10, 0.0 }, { kEnd, 100.0 } };
	g_moves[L"乱れ"] = { { kStart, 0.0 }, { kStart + 10, 50.0 }, { kEnd, 0.0 } };
	g_moves[L"乱流::変化"] = { { kStart, 0.0 }, { kEnd, 300.0 } };
	g_moves[L"動き::風"] = { { kStart, 0.0 }, { kEnd, 500.0 } };
	const auto moving = finish(kFrame, fluid);
	check(moving != plain && moving == in_order(kFrame) && moving == finish(kFrame, fluid), "移動で変えても、順に描いたのと同じ");
	g_track_reads = 0;
	finish(kFrame, fluid);
	check(g_track_reads < 17 * 4 + 40, "変わっていないときに読む数：" + std::to_string(g_track_reads));
	const int all = computed();
	finish(kFrame, fluid);
	g_moves[L"動き::風"] = { { kStart, 0.0 }, { kStart + 10, 0.0 }, { kEnd, 500.0 } };
	const auto later = finish(kFrame, fluid);
	check(later != moving && computed() - all > 12 + 20 + 9, "移動を変えると計算し直す");
	g_moves.clear();
	for (const auto& [name, value] : { std::pair(L"速さ", 100.0), std::pair(L"乱れ", usual), std::pair(L"乱流::変化", 100.0), std::pair(L"動き::風", 0.0) }) track(name)->value = value;
	check(finish(kFrame, fluid) == plain, "移動をやめれば元の絵");
	preroll->value = before_preroll;
}

// 力の場4つと、そのアンカー
void test_forces(void* fluid) {
	constexpr int kFrame = kStart + 20, kFirst = (4 + 4) * 4;  // アンカーの番号は、発生源4つと障害物4つの後ろ
	const auto track = [](const std::wstring& name) { return item<FILTER_ITEM_TRACK>(0, name.c_str()); };
	const auto select = [](const std::wstring& name, int value) { item<FILTER_ITEM_SELECT>(0, name.c_str())->value = value; };
	FILTER_ITEM_TRACK* const preroll = track(L"始まる前");
	const double before_preroll = std::exchange(preroll->value, 0.2);  // 速く終わるように
	const auto plain = finish(kFrame, fluid);
	const int before = clear_cache();
	finish(kFrame, fluid);
	track(L"力の場1::X")->value = 30.0;
	select(L"力の場1::種類", 1);
	track(L"力の場1::X")->value = 0.0;
	check(finish(kFrame, fluid) == plain && clear_cache() - before == 12 + 20, "数が0なら、力の場の項目では計算し直さない");

	// どの種類も、違う絵になる
	select(L"力の場::数", 1);
	track(L"力の場1::大きさ")->value = 80.0;
	std::vector<std::vector<float>> kinds;
	for (int kind = 0; kind < 4; kind++) {
		select(L"力の場1::種類", kind);
		kinds.push_back(finish(kFrame, fluid));
		const bool band = kind == 3;
		check(g_anchors.size() == (band ? 4u : 3u) && g_anchors.count(kFirst) && g_anchors.count(kFirst + 2) == (band ? 1u : 0u), "力の場のアンカー：" + std::to_string(kind));
		check(kinds.back() != plain && std::count(kinds.begin(), kinds.end(), kinds.back()) == 1, "力の場で絵が変わる：" + std::to_string(kind));
	}
	check(kinds[3] == in_order(kFrame), "順に描いたのと同じ");

	// 風の帯の向きと位置を、ドラッグで変える
	check(g_anchors[kFirst + 2].flag == ANCHOR_HANDLE::FLAG_SMALL_POINT && g_anchors[kFirst + 2].x == 100.0f && g_anchors[kFirst + 2].y == 0.0f, "向きのアンカーは、帯の外の右");
	drag(kFirst + 2, 0.0f, 50.0f);
	check(std::abs(track(L"力の場1::向き")->value - 90.0) < 0.01, "ドラッグで風の向きが変わる");
	check(finish(kFrame, fluid) != kinds[3], "向きで絵が変わる");
	drag(kFirst, 40.0f, -10.0f);
	check(track(L"力の場1::X")->value == 40.0 && track(L"力の場1::Y")->value == -10.0 && track(L"発生源1::X")->value == 0.0, "ドラッグで力の場が動く");
	track(L"力の場1::X")->value = track(L"力の場1::Y")->value = 0.0;

	// 「向き」は、風の帯だけに効く
	select(L"力の場1::種類", 2);
	const auto swirl = finish(kFrame, fluid);
	check(swirl == kinds[2], "渦巻きに「向き」は効かない");
	track(L"力の場1::向き")->value = 0.0;
	for (const auto& [name, value] : { std::pair(L"力の場1::強さ", -100.0), std::pair(L"力の場1::大きさ", 120.0), std::pair(L"力の場1::ぼかし", 0.0) }) {
		const double usual = std::exchange(track(name)->value, value);
		check(finish(kFrame, fluid) != swirl, "項目で絵が変わる：" + narrow(name));
		track(name)->value = usual;
	}
	track(L"力の場1::強さ")->value = 0.0;
	check(finish(kFrame, fluid) == plain, "強さが0なら、力の場はない");
	track(L"力の場1::強さ")->value = 100.0;

	// 動く力の場
	g_moves[L"力の場1::X"] = { { kStart, -60.0 }, { kEnd, 60.0 } };
	g_moves[L"力の場1::強さ"] = { { kStart, 0.0 }, { kStart + 10, 200.0 }, { kEnd, 0.0 } };
	const auto moving = finish(kFrame, fluid);
	check(moving != swirl && moving == in_order(kFrame) && g_anchors[kFirst].x > -60.0f && g_anchors[kFirst].x < 0.0f, "移動で動く力の場と、そのアンカー");
	g_moves.clear();
	track(L"力の場1::X")->value = 0.0;
	track(L"力の場1::強さ")->value = 100.0;

	// 4つとも使う
	select(L"力の場::数", 4);
	for (int k = 1; k <= 4; k++) {
		const std::wstring name = L"力の場" + std::to_wstring(k);
		select(name + L"::種類", k - 1);
		track(name + L"::大きさ")->value = 40.0;
		track(name + L"::X")->value = -75.0 + 30.0 * k;
	}
	const auto four = finish(kFrame, fluid);
	check(g_anchors.size() == 2 + 4 + 1 && four != plain && four == in_order(kFrame), "力の場4つ");
	select(L"力の場::数", 0);
	check(finish(kFrame, fluid) == plain, "数を0に戻せば、元の絵");
	preroll->value = before_preroll;
}

// 作り直した絵を捨てたあとで本物が描かれても、前と同じ結果になる
void test_remade(void* fluid) {
	constexpr int kFrame = kStart + 30;
	use_layer(true);
	item<FILTER_ITEM_SELECT>(0, L"発生源1::使う値")->value = 1;	 // 輝度
	auto* const memory = item<FILTER_ITEM_TRACK>(0, L"品質::メモリの上限");
	const double usual = std::exchange(memory->value, 0.0);
	g_video_offset = 0.1;
	g_video_shade = 0.003f;
	g_objects = { { 8, kLayer, kStart, kEnd, { kVideo, kOutput }, [](int) { return place(0.0f, 0.0f); } } };
	finish(kFrame, fluid);
	g_clear_cache(&g_edit);
	for (int frame = kStart; frame <= kFrame; frame++) finish(frame, fluid);
	clear_cache();
	g_video_shade = 0.0f;
	memory->value = usual;
	item<FILTER_ITEM_SELECT>(0, L"発生源1::使う値")->value = 0;
	use_layer(false);
}

// 変わらない絵を写し直すと、本物と作り直した絵の、色の丸めの違いが混ざる。写し直しても、同じフレームの結果は変わらない
void test_copied(void* fluid) {
	const auto track = [](const std::wstring& name) { return item<FILTER_ITEM_TRACK>(0, name.c_str()); };
	use_layer(false);
	item<FILTER_ITEM_SELECT>(0, L"障害物::数")->value = 1;
	item<FILTER_ITEM_SELECT>(0, L"障害物1::種類")->value = 0;
	track(L"障害物1::レイヤー")->value = kLayer + 1;
	const double before_preroll = std::exchange(track(L"始まる前")->value, 0.1);  // 速く終わるように
	g_shape_shade = 0.003f;
	constexpr int kFirst = kStart + 10;
	const auto grows = [](int end) {
		return FakeObject{ 31, kLayer, kFirst, end, { kShape, kOutput }, [=](int frame) {
			OBJECT_IMAGE_PARAM p = place(0.0f, 0.0f);
			p.sx = p.sy = 1.0f + static_cast<float>(frame - kFirst) / static_cast<float>(end - kFirst);
			return p;
		}, true };
	};

	// 物の終わりを変える。始まりのフレームは、変わっていない（v0.3.3 の実機の「違った数 1」と同じ出方）
	g_objects = { grows(kStart + 24) };
	finish(kStart + 20, fluid);	 // 本物を写す
	g_objects = { grows(kStart + 40) };
	g_clear_cache(&g_edit);
	g_executed = 0;
	finish(kStart + 50, fluid);	 // 今は出ていない
	clear_cache();
	check(g_executed == 0, "終わりを変えても、写した絵を使い続ける");

	// 絵が上限を超えて捨てられてから、また要るとき
	auto* const memory = track(L"品質::メモリの上限");
	const double usual = std::exchange(memory->value, 0.0);
	FakeEffect changing = kShape;
	changing.moves["サイズ"] = { { kStart + 41, 10.0 }, { kStart + 60, 48.0 } };
	g_objects.push_back({ 32, kLayer, kStart + 41, kStart + 60, { changing, kOutput }, [](int) { return place(0.0f, 0.0f); } });
	finish(kStart + 60, fluid);
	for (const int frame : { kStart + 20, kStart + 60, kStart + 20 }) {
		g_clear_cache(&g_edit);
		finish(frame, fluid);
	}
	clear_cache();
	memory->value = usual;
	g_shape_shade = 0.0f;

	// 先に作り直しておいた絵を、あとで本物と見比べるとき
	g_objects = { { 33, kLayer, kStart, kStart + 60, { changing, kOutput }, [](int) { return place(0.0f, 0.0f); } } };
	g_objects.front().effects.front().moves["サイズ"] = { { kStart, 10.0 }, { kStart + 60, 48.0 } };
	g_remake_shade = 0.003f;
	finish(kStart + 30, fluid);
	g_clear_cache(&g_edit);
	for (int frame = kStart + 5; frame <= kStart + 30; frame++) finish(frame, fluid);
	clear_cache();
	g_remake_shade = 0.0f;
	track(L"始まる前")->value = before_preroll;
	item<FILTER_ITEM_SELECT>(0, L"障害物::数")->value = 0;
	g_objects.clear();
}

// グループ制御で動く物を、発生源にする
void test_groups(void* fluid) {
	constexpr int kFrame = kStart + 14;
	use_layer(true);
	const auto group = [](int layer, const char* reach) {
		const FakeEffect effect{ "グループ制御",
								 EDIT_HANDLE::EFFECT_TYPE_CONTROL,
								 { { "X", "0.00" }, { "Y", "0.00" }, { "Z", "0.00" }, { "中心X", "0.00" }, { "中心Y", "0.00" }, { "X軸回転", "0.00" }, { "Z軸回転", "0.00" }, { "拡大率", "100.000" }, { "対象レイヤー数", reach } },
								 {},
								 true };
		return FakeObject{ 100 + layer, layer, kStart - 5, kEnd, { effect }, {}, true };
	};
	const auto shape = [](std::function<OBJECT_IMAGE_PARAM(int)> pose) { return FakeObject{ 1, kLayer, kStart, kEnd, { kShape, kOutput }, std::move(pose), true }; };
	const auto still = [](int) { return place(60.0f, 30.0f); };
	const auto near_to = [](const std::vector<float>& a, const std::vector<float>& b) {
		float most = 0.0f;
		for (size_t i = 0; i < a.size(); i++) most = std::max(most, std::abs(a[i] - b[i]));
		return most < 0.002f;
	};
	// グループ制御なしで、物を pose のとおりに動かした絵
	const auto direct = [&](std::function<OBJECT_IMAGE_PARAM(int)> pose) {
		const auto keep = std::exchange(g_objects, { shape(std::move(pose)) });
		auto pixels = finish(kFrame, fluid);
		g_objects = keep;
		return pixels;
	};
	const auto alone = direct(still);

	// 位置。端の値の間をまっすぐ動く
	const auto run_x = [](int frame) { return -120.0f + 2.0f * static_cast<float>(frame - kStart); };
	const std::map<int, double> across = { { kStart, -120.0 }, { kStart + 100, 80.0 } };
	const auto slid = direct([&](int frame) { return place(60.0f + run_x(frame), 30.0f); });
	g_objects = { group(kLayer - 1, "1"), shape(still) };
	g_objects[0].effects[0].moves["X"] = across;
	check(near_to(finish(kFrame, fluid), slid) && !near_to(slid, alone), "グループ制御の動きに付いて行く");
	check(logged({ "グループ制御を見つけた", "レイヤー6", "対象レイヤー数 1" }), "グループ制御のログ");
	check(near_to(in_order(kFrame), slid), "順に描いても同じ");

	// 対象にならないとき
	g_objects[1].joins = false;
	check(near_to(finish(kFrame, fluid), alone), "対象から外した物は動かない");
	g_objects[1].joins = true;
	check(near_to(finish(kFrame, fluid), slid), "対象に戻せば動く");
	g_objects[0].layer = kLayer - 2;
	check(near_to(finish(kFrame, fluid), alone), "対象レイヤー数より下の物は動かない");
	g_objects[0].effects[0].items.back().second = "0";
	check(near_to(finish(kFrame, fluid), slid), "対象レイヤー数が0なら、下の全部が動く");

	// 拡大率・回転・中心と、グループ制御のグループ制御
	g_objects.push_back(group(kLayer - 1, "1"));
	auto& inner = g_objects.back().effects[0];
	inner.items[7].second = "150.000";
	inner.items[3].second = "10.00";
	inner.moves["Z軸回転"] = { { kStart, 0.0 }, { kStart + 100, 300.0 } };
	const auto turned = direct([&](int frame) {
		const double a = 3.0 * (frame - kStart) * 3.14159265358979 / 180.0, x = (60.0 - 10.0) * 1.5, y = 30.0 * 1.5;
		OBJECT_IMAGE_PARAM p = place(run_x(frame) + static_cast<float>(std::cos(a) * x - std::sin(a) * y), static_cast<float>(std::sin(a) * x + std::cos(a) * y));
		p.sx = p.sy = 1.5f;
		p.rz = 3.0f * static_cast<float>(frame - kStart);
		return p;
	});
	check(near_to(finish(kFrame, fluid), turned) && !near_to(turned, slid), "重なったグループ制御の、拡大率と回転と中心");
	g_objects.back().joins = false;
	check(!near_to(finish(kFrame, fluid), turned), "上のグループ制御の対象から外す");
	g_objects.pop_back();

	// 「流体」も同じグループ制御で動くなら、「流体」から見た位置は変わらない
	g_object.layer = g_object.effect_layer = kLayer - 1;
	g_object.flag = OBJECT_INFO::FLAG_GROUP_TARGET;
	check(near_to(finish(kFrame, fluid), alone), "「流体」と一緒に動く分は入れない");
	check(g_log_errors == 0, "ここまで注意は出ない");
	g_object.layer = g_object.effect_layer = 0;
	g_object.flag = 0;

	// 見ない物があれば、ログに出す
	g_objects[0].effects[0].items[5].second = "30.00";
	g_objects[0].effects.push_back({ "ぼかし", EDIT_HANDLE::EFFECT_TYPE_FILTER, { { "範囲", "5" } }, {}, true });
	finish(kFrame, fluid);
	check(g_log_errors == 2 && logged({ "グループ制御のX軸" }) && logged({ "グループ制御に足した効果" }), "見ない設定を知らせる");
	g_objects[0].effects.pop_back();
	g_objects[0].effects[0].items.back().first = "範囲";
	finish(kFrame, fluid);
	check(g_log_errors == 3 && logged({ "グループ制御の項目の名前", "拡大率、範囲" }), "項目の名前が違うことを知らせる");
	use_layer(false);
	g_log_errors = 0;
	clear_cache();
}

// 過去の絵の記録、足りないときの帯、「事前計算」
void test_past(void* fluid) {
	constexpr int kFrame = kStart + 30;
	use_layer(true);

	// 作り直せるか分からない物。描かれたときの絵を使う
	const FakeEffect odd{ "謎の入力", EDIT_HANDLE::EFFECT_TYPE_INPUT, { { "サイズ", "40" } }, {}, true };
	g_objects = { { 6, kLayer, kStart, kEnd, { odd, kOutput }, [=](int) { return place(0.0f, 0.0f); } } };
	g_log_errors = 0;
	const auto lacking = draw(0, kFrame, fluid);
	check(has_band(lacking) && logged({ "過去の絵が足りません" }) && g_log_errors == 1, "過去の絵が足りないときの帯");
	check(has_band(draw(0, kFrame, fluid)) && g_log_errors == 1, "ログは1回だけ");
	g_state = EDIT_HANDLE::EDIT_STATE_SAVE;
	check(has_band(draw(0, kFrame, fluid)), "書き出した絵にも帯を出す");
	const auto played = in_order(kFrame);
	check(!has_band(played), "順に描けば足りる");
	g_state = EDIT_HANDLE::EDIT_STATE_EDIT;

	// 「事前計算」
	auto* const button = item<FILTER_ITEM_BUTTON>(0, L"品質::事前計算");
	const auto press = [&] { button->callback2(&g_edit, &g_object, g_tables[0]->name, button->name); };
	const auto pump = [&](int frames) {	 // frames だけ描いて、知らせる
		const ULONGLONG end = GetTickCount64() + 60000;
		while (frames > 0 && GetTickCount64() < end) {
			MSG m;
			while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
			if (g_renderings.empty()) {
				Sleep(1);
				continue;
			}
			const Rendering r = g_renderings.front();
			g_renderings.pop_front();
			draw(0, r.frame, fluid);
			r.done(r.param, r.frame, nullptr, 0, 0, 0);
			frames--;
		}
		return frames == 0;
	};
	press();
	check(logged({ "事前計算を始めた", "120 フレーム" }) && pump(5), "事前計算を始める");
	const auto during = draw(0, kFrame, fluid);
	check(has_band(during) && during != lacking, "事前計算の間は、済んだ所までの絵と帯");
	press();
	check(logged({ "事前計算をやめた", "5 / 120" }), "もう一度押すと、やめる");
	g_renderings.clear();
	press();
	check(pump(120), "全部のフレームを描かせる");
	const int before = g_redraws;
	for (int i = 0; i < 200 && g_redraws == before; i++) {
		MSG m;
		while (PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
		Sleep(5);
	}
	check(logged({ "事前計算が終わった", "120 フレーム" }) && g_redraws > before, "終わったら描き直す");
	check(finish(kFrame, fluid) == played, "事前計算のあとは、どこから見ても正しい絵");
	g_clear_cache(&g_edit);
	check(logged({ "過去の絵", "残した" }) && finish(kFrame, fluid) == played, "キャッシュを消しても、記録した絵は残る");

	// 記録した絵と違う物が描かれたら、前の絵は使わない
	g_brightness = 128;
	draw(0, kFrame, fluid);
	const auto dimmed = finish(kFrame, fluid);
	g_brightness = 255;
	check(dimmed != played, "描かれた絵が変わったら、記録を取り替える");

	// 作り直した絵が本物と違えば、記録を使う
	g_wrong_remake = true;
	g_objects = { { 7, kLayer, kStart, kEnd, { kShape, kOutput }, [=](int) { return place(0.0f, 0.0f); } } };
	g_objects[0].effects[0].moves["サイズ"] = { { kStart, 10.0 }, { kEnd, 129.0 } };
	check(has_band(draw(0, kFrame, fluid)) && logged({ "記録した物を使う", "本物と違う" }), "作り直せていないことに気付く");
	g_wrong_remake = false;
	use_layer(false);
	g_log_errors = 0;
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

// 再生・戻り・色・表示
void test_play(void* fluid) {
	auto* view = item<FILTER_ITEM_SELECT>(0, L"表示");
	// 再生して、途中の絵を覚える
	std::map<int, std::vector<float>> played;
	for (int frame = kStart; frame < kStart + 70; frame++) {
		auto pixels = draw(0, frame, fluid);
		if (frame % 23 == 0) played[frame] = std::move(pixels);
	}
	const auto& last = played.rbegin()->second;
	check(last.size() == static_cast<size_t>(kWidth * kHeight * 4), "流体の大きさは画面と同じ");
	const size_t source = (static_cast<size_t>(kHeight / 2 + 50) * kWidth + kWidth / 2) * 4;  // 発生源の真ん中
	check(last[source] > 0.6f && last[source + 3] > 0.9f && last[3] == 0.0f, "発生源に煙があり（影で少し暗い）、隅は透明");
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
}

//----------------------------------------------------------------------
// 流体化

constexpr int kOwnWidth = 80, kOwnHeight = 50;

// 「流体化」を掛ける絵。画素ごとに色が違う
std::vector<uint16_t> own_pixels(int width = kOwnWidth, int height = kOwnHeight) {
	std::vector<uint16_t> pixels;
	for (int y = 0; y < height; y++)
		for (int x = 0; x < width; x++) {
			const float a = x < 4 || x >= width - 4 ? 0.5f : 1.0f;
			for (const float v : { a * static_cast<float>(x) / kOwnWidth, a * static_cast<float>(y) / kOwnHeight, a * ((x / 8 + y / 8) % 2 ? 0.9f : 0.1f), a }) pixels.push_back(f2d::float_to_half(v));
		}
	return pixels;
}
OBJECT_IMAGE_PARAM placed(float x, float y, float scale = 1.0f, float angle = 0.0f) {
	OBJECT_IMAGE_PARAM p{};
	p.x = x;
	p.y = y;
	p.rz = angle;
	p.sx = p.sy = scale;
	p.sz = p.alpha = 1.0f;
	return p;
}
// scene_frame で「流体化」を掛けて、できた絵を返す
std::vector<float> melt(int scene_frame, int width = kOwnWidth, int height = kOwnHeight) {
	g_images[L"object"] = create_image(width, height, Color{});
	const auto pixels = own_pixels(width, height);
	g_context->UpdateSubresource(image(L"object"), 0, nullptr, pixels.data(), static_cast<UINT>(width) * 8, 0);
	g_param = {};
	return draw(1, scene_frame, g_fluidize);
}
// 掛ける物の設定から決まる絵に掛ける
std::vector<float> melt_real(int scene_frame) {
	g_images[L"object"] = real_image(g_objects.front(), scene_frame);
	g_param = {};
	return draw(1, scene_frame, g_fluidize);
}
std::vector<float> own_values(int width = kOwnWidth, int height = kOwnHeight) {
	std::vector<float> out;
	for (const uint16_t p : own_pixels(width, height)) out.push_back(f2d::half_to_float(p));
	return out;
}
// 出た絵の大きさ
std::pair<int, int> shown_size() {
	D3D11_TEXTURE2D_DESC d{};
	image(L"object")->GetDesc(&d);
	return { static_cast<int>(d.Width), static_cast<int>(d.Height) };
}
// shown（幅 width）の真ん中に、original（幅と高さは own）がそのままあり、外は透明か
bool centered(const std::vector<float>& shown, int width, int height, const std::vector<float>& original, int own_width, int own_height, bool clear_outside = true) {
	const int left = (width - own_width) / 2, top = (height - own_height) / 2;
	for (int y = 0; y < height; y++)
		for (int x = 0; x < width; x++) {
			const bool inside = x >= left && y >= top && x < left + own_width && y < top + own_height;
			if (!inside && !clear_outside) continue;
			for (int c = 0; c < 4; c++) {
				const float want = inside ? original[static_cast<size_t>(((y - top) * own_width + x - left) * 4 + c)] : 0.0f;
				if (std::abs(shown[static_cast<size_t>((y * width + x) * 4 + c)] - want) > 0.002f) return false;
			}
		}
	return true;
}
double total_ink(const std::vector<float>& a) {
	double sum = 0.0;
	for (size_t i = 3; i < a.size(); i += 4) sum += a[i];
	return sum;
}
const FakeEffect kFluidize{ "流体化", EDIT_HANDLE::EFFECT_TYPE_FILTER, {}, {}, true };
// 「流体化」の試しを始める。掛ける物は、input の上に「流体化」を付けた物
void begin_fluidize(const FakeEffect& input) {
	g_fluidize = g_tables[1]->func_create(12);
	g_objects.clear();
	g_objects.push_back({ 50, 0, kStart, kEnd, { input, kFluidize }, {} });
	g_own_pose = [](int) { return placed(0.0f, 0.0f); };
	item<FILTER_ITEM_TRACK>(1, L"品質::待つ時間")->value = 60.0;
}
void end_fluidize() {
	g_tables[1]->func_destroy(12, std::exchange(g_fluidize, nullptr));
	g_objects.clear();
}
// 画面の真ん中から (x, y) の画素の、c 番目の値
float at_pixel(const std::vector<float>& a, int x, int y, size_t c) { return a[(static_cast<size_t>(kHeight / 2 + y) * kWidth + static_cast<size_t>(kWidth / 2 + x)) * 4 + c]; }
// 絵のある画素の、x の範囲の中の不透明度の合計
double ink(const std::vector<float>& a, int from, int to) {
	double sum = 0.0;
	for (int y = 0; y < kHeight; y++)
		for (int x = from; x < to; x++) sum += a[(static_cast<size_t>(y) * kWidth + static_cast<size_t>(x + kWidth / 2)) * 4 + 3];
	return sum;
}

void test_fluidize(void*) {
	begin_fluidize(kShape);
	const std::vector<float> original = own_values();
	auto* const restore = item<FILTER_ITEM_TRACK>(1, L"復元度");
	auto* const strength = item<FILTER_ITEM_TRACK>(1, L"強さ");
	auto* const swirl = item<FILTER_ITEM_TRACK>(1, L"渦");
	auto* const turbulence = item<FILTER_ITEM_TRACK>(1, L"乱れ");
	auto* const start = item<FILTER_ITEM_TRACK>(1, L"開始");
	const auto screen = static_cast<size_t>(kWidth * kHeight * 4);

	// 動き始める前と、復元度100%は、全画素が元の絵と同じ
	check(melt(kStart) == original, "始まりは、元の絵のまま");
	restore->value = 100.0;
	const auto kept = melt(kStart + 40);
	check(kept == original && g_param.sx == 1.0f && g_param.x == 0.0f, "復元度100%は、元の絵と全画素が同じ");
	restore->value = 0.0;

	// 進めると溶ける。戻っても、別に作っても同じ絵
	const auto later = melt(kStart + 40), early = melt(kStart + 10);
	check(later.size() == screen && later != early && ink(later, -kWidth / 2, kWidth / 2) > 1000.0, "溶けた絵が、画面の大きさで出る");
	check(melt(kStart + 40) == later && melt(kStart + 10) == early, "戻っても同じ絵");
	void* const first = std::exchange(g_fluidize, g_tables[1]->func_create(13));
	check(melt(kStart + 40) == later, "別に作っても同じ絵");
	g_tables[1]->func_destroy(13, std::exchange(g_fluidize, first));
	double low = 0.0, high = 0.0;
	for (int y = -kHeight / 2; y < kHeight / 2; y++)
		for (int x = -kWidth / 2; x < kWidth / 2; x++) (y < 0 ? high : low) += at_pixel(later, x, y, 3);
	check(low > high * 1.05, "溶けた絵は、下へ落ちる");

	// 復元度は見た目だけ。途中では、元の絵に近づく
	clear_cache(1);
	melt(kStart + 40);
	restore->value = 50.0;
	const auto half = melt(kStart + 40);
	check(half != later && half.size() == screen, "復元度で絵が変わる");
	restore->value = 0.0;
	auto* const bleed = item<FILTER_ITEM_TRACK>(1, L"絵::にじみ");
	bleed->value = 100.0;
	const auto wet = melt(kStart + 40);
	check(wet != later && std::abs(ink(wet, -kWidth / 2, kWidth / 2) / ink(later, -kWidth / 2, kWidth / 2) - 1.0) < 0.15, "にじみで絵が変わり、量はあまり変わらない");
	bleed->value = 0.0;
	check(melt(kStart + 40) == later, "にじみを0に戻せば、元の絵");
	check(clear_cache(1) > 0, "「流体化」のキャッシュを消せる");

	// 力がなければ、置いた所に、元の絵がそのまま出る。位置・拡大率・角度は打ち消す
	strength->value = swirl->value = turbulence->value = 0.0;
	const auto still = melt(kStart + 5);
	check(std::abs(at_pixel(still, 3, 2, 0) - original[(static_cast<size_t>(kOwnHeight / 2 + 2) * kOwnWidth + kOwnWidth / 2 + 3) * 4]) < 0.01f && at_pixel(still, kOwnWidth / 2 + 2, 0, 3) == 0.0f, "力がなければ、元の絵のまま");
	g_own_pose = [](int) { return placed(40.0f, -20.0f, 2.0f, 90.0f); };
	const auto turned = melt(kStart + 5);
	check(g_param.x == -40.0f && g_param.y == 20.0f && g_param.sx == 0.5f && g_param.rz == -90.0f, "オブジェクトの位置・拡大率・角度を打ち消す");
	// 90度回すと、絵の右が下になる
	check(at_pixel(turned, 40, -20 + 60, 0) > at_pixel(turned, 40, -20 - 60, 0) + 0.3f && at_pixel(turned, 40 + 60, -20, 3) == 0.0f, "回して大きくした絵が、画面の同じ所に出る");
	g_own_pose = [](int) { return placed(0.0f, 0.0f); };

	// 開始
	strength->value = 100.0;
	start->value = 0.5;
	check(melt(kStart + 30) == original && melt(kStart + 50).size() == screen, "「開始」までは、元の絵のまま");
	start->value = 0.0;

	// 速く動かすと、大きく流れた物は、その場に残る
	auto* const kind = item<FILTER_ITEM_SELECT>(1, L"種類");
	kind->value = 1;
	strength->value = 1000.0;
	swirl->value = 20.0;
	turbulence->value = 30.0;
	g_own_pose = [](int frame) { return placed(std::clamp(-90.0f + 9.0f * static_cast<float>(frame - kStart - 30), -90.0f, 90.0f), 0.0f); };
	check(melt(kStart + 30).size() == screen, "動き始める前");
	const auto tail = melt(kStart + 50);
	std::printf("後ろに残った量 %.0f、付いて行った量 %.0f\n", ink(tail, -100, 40), ink(tail, 50, 160));
	check(ink(tail, -100, 40) > 100.0 && ink(tail, 50, 160) > 1500.0, "動かすと、絵は付いて行き、溶けた物は残る");
	g_own_pose = [](int) { return placed(0.0f, 0.0f); };
	kind->value = 0;
	strength->value = 100.0;

	// フィルタオブジェクト：大きさを変えず、縁の外は、縁の色の続き
	g_object.flag = OBJECT_INFO::FLAG_FILTER_OBJECT;
	g_images[L"object"] = create_image(kWidth, kHeight, { { 0.2f, 0.4f, 0.6f, 1.0f } });
	ID3D11Texture2D* const framed = image(L"object");
	g_param = {};
	const auto all = draw(1, kStart + 20, g_fluidize);
	check(image(L"object") == framed && std::all_of(all.begin(), all.end(), [](float v) { return v > 0.19f; }) && g_param.sx == 1.0f, "フィルタオブジェクトでは、画面の全体が溶け、縁に穴があかない");
	g_object.flag = 0;

	// 表示
	auto* const view = item<FILTER_ITEM_SELECT>(1, L"表示");
	const auto result = melt(kStart + 20);
	for (const int kind : { 1, 2, 4, 6, 7 }) {
		view->value = kind;
		check(melt(kStart + 20) != result, "表示 " + std::to_string(kind));
	}
	view->value = 0;
	check(melt(kStart + 20) == result, "表示を戻すと元の絵");

	// 1つの「流体化」が、2つの物に掛かるとき（グループ制御に付けたとき）も、別々に続きから計算する
	clear_cache(1);
	const auto both = [&](int frame) {
		g_object.id = 50;
		const auto a = melt(frame);
		g_object.id = 51;
		g_own_pose = [](int) { return placed(50.0f, 0.0f); };
		const auto b = melt(frame);
		g_own_pose = [](int) { return placed(0.0f, 0.0f); };
		return a != b;
	};
	bool apart = true;
	for (int frame = kStart + 1; frame <= kStart + 20; frame++) apart = both(frame) && apart;
	g_object.id = 0;
	check(apart, "2つの物に掛けると、別々の絵になる");
	check(clear_cache(1) >= 20, "2つの物の、それぞれの続きから計算する");

	// 力の場のアンカーは、画面の位置に出る
	item<FILTER_ITEM_SELECT>(1, L"力の場::数")->value = 1;
	melt(kStart + 2);
	check(!g_anchors.empty() && g_anchors.begin()->second.flag == ANCHOR_HANDLE::FLAG_SCREEN_POSITION, "アンカーは画面の位置に置く");
	drag(g_anchors.begin()->first, 33.0f, 44.0f);
	check(item<FILTER_ITEM_TRACK>(1, L"力の場1::X")->value == 33.0 && item<FILTER_ITEM_TRACK>(1, L"力の場1::Y")->value == 44.0, "ドラッグで「流体化」の項目が変わる");
	item<FILTER_ITEM_SELECT>(1, L"力の場::数")->value = 0;

	// 事前計算
	item<FILTER_ITEM_BUTTON>(1, L"品質::事前計算")->callback2(&g_edit, nullptr, L"流体化", L"品質::事前計算");
	check(logged({ "事前計算を始めた" }), "「流体化」も事前計算できる");
	item<FILTER_ITEM_BUTTON>(1, L"品質::事前計算")->callback2(&g_edit, nullptr, L"流体化", L"品質::事前計算");
	end_fluidize();
}

// 端から in 画素だけ内側の、1周の、いちばん濃い所
float most_at_edge(const std::vector<float>& image, int width, int height, int in) {
	float most = 0.0f;
	for (int y = in; y < height - in; y++)
		for (int x = in; x < width - in; x++)
			if (x == in || y == in || x == width - 1 - in || y == height - 1 - in) most = std::max(most, image[static_cast<size_t>(y * width + x) * 4 + 3]);
	return most;
}

// 範囲「絵のまわり」と、個別オブジェクト
void test_around(void*) {
	begin_fluidize(kShape);
	auto* const range = item<FILTER_ITEM_SELECT>(1, L"範囲");
	auto* const margin = item<FILTER_ITEM_TRACK>(1, L"余白");
	auto* const strength = item<FILTER_ITEM_TRACK>(1, L"強さ");
	auto* const swirl = item<FILTER_ITEM_TRACK>(1, L"渦");
	auto* const turbulence = item<FILTER_ITEM_TRACK>(1, L"乱れ");
	range->value = 1;
	margin->value = 20.0;
	const auto melted = melt(kStart + 30);
	check(shown_size() == std::pair(128, 128) && total_ink(melted) > 1000.0, "絵と余白の大きさで出る");
	strength->value = 600.0;
	const auto poured = melt(kStart + 14);
	check(most_at_edge(poured, 128, 128, 0) < 0.01f && most_at_edge(poured, 128, 128, 20) > 0.5f, "余白の外へ流れ出る所は、だんだん透明になる");
	strength->value = 100.0;
	check(melt(kStart) == own_values() && melt(kStart + 30) == melted, "始まりは元の絵のまま。戻っても同じ絵");
	// オブジェクトを動かしても、絵と一緒に動くだけで、計算し直さない
	clear_cache(1);
	melt(kStart + 30);
	g_own_pose = [](int frame) { return placed(static_cast<float>(frame), -20.0f, 2.0f, 90.0f); };
	check(melt(kStart + 30) == melted && g_param.x == 0.0f && g_param.sx == 1.0f && g_param.rz == 0.0f, "動かしても同じ絵で、位置を打ち消さない");
	g_own_pose = [](int) { return placed(0.0f, 0.0f); };
	margin->value = 100.0;
	check(melt(kStart + 30) != melted && shown_size() == std::pair(320, 256), "余白で大きさが変わる");
	margin->value = 20.0;

	// 大きさが奇数の絵でも、画素がずれない
	strength->value = swirl->value = turbulence->value = 0.0;
	const auto odd = melt(kStart + 5, 81, 49);
	check(shown_size() == std::pair(127, 127) && centered(odd, 127, 127, own_values(81, 49), 81, 49), "奇数の大きさでも、真ん中に元の絵がある");
	check(centered(melt(kStart + 5), 128, 128, own_values(), kOwnWidth, kOwnHeight), "力がなければ、元の絵のまま");
	strength->value = 100.0;
	turbulence->value = 30.0;

	// 力の場のアンカーは、オブジェクトの真ん中から
	item<FILTER_ITEM_SELECT>(1, L"力の場::数")->value = 1;
	melt(kStart + 2);
	check(!g_anchors.empty() && g_anchors.begin()->second.flag == 0, "アンカーは、オブジェクトと一緒に動く");
	item<FILTER_ITEM_SELECT>(1, L"力の場::数")->value = 0;

	// 障害物にしたレイヤーは、画面で見えるとおりに当たる
	g_objects.push_back({ 60, 5, kStart, kEnd, { kShape, kOutput }, [](int) { return place(0.0f, 45.0f); } });
	item<FILTER_ITEM_SELECT>(1, L"障害物::数")->value = 1;
	item<FILTER_ITEM_SELECT>(1, L"障害物1::種類")->value = 0;
	item<FILTER_ITEM_TRACK>(1, L"障害物1::レイヤー")->value = 6.0;
	const auto blocked = melt(kStart + 20);
	g_objects[1].pose = [](int) { return place(500.0f, 45.0f); };
	const auto missed = melt(kStart + 20);
	g_own_pose = [](int) { return placed(500.0f, 0.0f); };
	const auto together = melt(kStart + 20);
	check(blocked != missed && together == blocked, "障害物のレイヤーは、絵から見た位置に置く");
	item<FILTER_ITEM_SELECT>(1, L"障害物::数")->value = 0;
	g_objects.pop_back();

	// 画面と平らでない物と、カメラ制御の対象は、「画面全体」でも絵のまわり
	range->value = 0;
	g_own_pose = [](int) { return placed(0.0f, 0.0f); };
	melt(kStart + 3);
	check(shown_size() == std::pair(kWidth, kHeight), "画面全体");
	g_own_pose = [](int frame) {
		auto p = placed(0.0f, 0.0f);
		p.ry = static_cast<float>(frame - kStart);
		return p;
	};
	melt(kStart + 3);
	check(shown_size() == std::pair(128, 128) && g_param.ry == 0.0f && logged({ "X軸・Y軸の回転かZ", "絵のまわり" }), "Y軸で回る物は、絵のまわり");
	g_own_pose = [](int) { return placed(0.0f, 0.0f); };
	g_object.flag = OBJECT_INFO::FLAG_CAMERA_TARGET;
	melt(kStart + 3);
	check(shown_size() == std::pair(128, 128) && logged({ "カメラ制御", "絵のまわり" }), "カメラ制御の対象は、絵のまわり");
	g_object.flag = 0;

	// 個別オブジェクト：1つずつ別に、続きから計算する
	clear_cache(1);
	g_object.num = 3;
	std::vector<float> last[3];
	bool read_again = false;
	for (int frame = kStart + 1; frame <= kStart + 20; frame++)
		for (int i = 0; i < 3; i++) {
			g_object.index = i;
			g_same_scene = i != 0;	// 1回の描画の中で、続けて呼ばれる
			const int reads = g_alias_reads;
			last[i] = melt(frame);
			read_again = read_again || (i != 0 && g_alias_reads != reads);
		}
	g_same_scene = false;
	check(!read_again, "2つ目からは、重い設定の文字列を読み直さない");
	check(shown_size() == std::pair(128, 128) && last[0] != last[1] && last[1] != last[2], "個別オブジェクトは、1つずつ違う形に溶ける");
	check(logged({ "個別オブジェクト（3個）", "絵のまわり" }), "個別オブジェクトのログ");
	check(melt(kStart + 20) == last[2], "もう一度描いても同じ絵");
	const int computed = clear_cache(1);
	check(computed >= 60 && logged({ "キャッシュを消した（流体化、", "個の合計" }), "消したときのログは、全部の合計を1行で出す");
	g_object.index = 1;
	check(melt(kStart + 20) == last[1], "消して計算し直しても同じ絵");
	g_object.num = 1;
	g_object.index = 0;
	swirl->value = 20.0;
	margin->value = 200.0;
	end_fluidize();
}

// 「絵を出し続ける」
void test_emit(void*) {
	constexpr int kFrame = kStart + 30;
	begin_fluidize(kShape);
	auto* const emit = item<FILTER_ITEM_CHECK>(1, L"絵::絵を出し続ける");
	auto* const restore = item<FILTER_ITEM_TRACK>(1, L"復元度");
	auto* const strength = item<FILTER_ITEM_TRACK>(1, L"強さ");
	auto* const range = item<FILTER_ITEM_SELECT>(1, L"範囲");
	emit->value = true;
	strength->value = 300.0;
	const std::vector<float> original = own_values();
	const auto flowed = melt(kFrame);
	check(shown_size() == std::pair(kWidth, kHeight) && total_ink(flowed) > total_ink(original) * 1.1, "絵から、色が流れ出る");
	check(at_pixel(flowed, 10, 5, 0) == original[static_cast<size_t>((kOwnHeight / 2 + 5) * kOwnWidth + kOwnWidth / 2 + 10) * 4], "絵のある所は、元の絵のまま");
	check(melt(kStart) == original && melt(kFrame) == flowed, "始まりは元の絵のまま。戻っても同じ絵");
	restore->value = 100.0;
	check(melt(kFrame) == original, "復元度100%は、元の絵と全画素が同じ");
	restore->value = 50.0;
	const double half = total_ink(melt(kFrame));
	check(half < total_ink(flowed) && half > total_ink(original), "復元度を上げると、流れた色だけが薄くなる");
	restore->value = 0.0;
	// 動かすと、尾を引く
	g_own_pose = [](int frame) { return placed(static_cast<float>(frame - kFrame) * 4.0f, 0.0f); };
	const auto tail = melt(kFrame);
	check(ink(tail, -140, -60) > ink(flowed, -140, -60) + 200.0, "動かすと、通った所に色が残る");
	g_own_pose = [](int) { return placed(0.0f, 0.0f); };
	range->value = 1;
	const auto around = melt(kFrame);
	check(shown_size() == std::pair(512, 512) && total_ink(around) > total_ink(original) * 1.1, "絵のまわりでも動く");
	range->value = 0;
	// 画面全体の絵では使わない
	g_object.flag = OBJECT_INFO::FLAG_FILTER_OBJECT;
	g_images[L"object"] = create_image(kWidth, kHeight, { { 0.2f, 0.4f, 0.6f, 1.0f } });
	g_param = {};
	draw(1, kFrame, g_fluidize);
	check(logged({ "「絵を出し続ける」", "使いません" }), "画面の全体に掛けたときは、ログに出す");
	g_object.flag = 0;
	check(clear_cache(1) > 0, "計算し直しても同じ結果");
	end_fluidize();

	// 動画：過去の絵を、設定から作り直す
	begin_fluidize(kVideo);
	g_video_offset = 0.01;	 // コマがちょうど替わる時刻の、小数の丸めに左右されないように
	const auto jumped = melt_real(kFrame);
	check(!has_band(jumped) && logged({ "「流体化」を掛けた絵", "設定から作り直す" }), "動画は、途中から見ても、過去の絵を作り直せる");
	for (int frame = kStart + 1; frame < kFrame; frame++) melt_real(frame);
	check(melt_real(kFrame) == jumped, "順に見ても同じ絵");
	g_video_offset = 0.0;
	end_fluidize();

	// 作り直せるか分からない物は、描かれたときの絵を使う
	begin_fluidize({ "謎の入力", EDIT_HANDLE::EFFECT_TYPE_INPUT, { { "サイズ", "40" } }, {}, true });
	g_log_errors = 0;
	check(has_band(melt_real(kFrame)) && logged({ "過去の絵が足りません" }) && g_log_errors == 1, "過去の絵が足りないときの帯");
	g_log_errors = 0;
	for (int frame = kStart + 1; frame < kFrame; frame++) melt_real(frame);
	const auto played = melt_real(kFrame);
	check(!has_band(played) && total_ink(played) > 40.0 * 40.0 * 1.1, "順に描けば足りる");
	melt_real(kStart + 10);
	check(melt_real(kFrame) == played, "戻っても同じ絵");
	check(clear_cache(1) > 0 && melt_real(kFrame) == played, "キャッシュを消しても、記録した絵は残る");
	emit->value = false;
	strength->value = 100.0;
	end_fluidize();
}

void test_times(void* fluid) {
	// 時間の結果は、遅れて届いたり、測れなかったりするので、出るまで計算し直す
	const auto timed = [] { return logged({ "計算の時間", "320x180", "分割 2" }); };
	for (int i = 0; i < 40 && !timed(); i++) {
		clear_cache();
		for (int frame = kStart; frame <= kStart + 60; frame += 5) draw(0, frame, fluid);
	}
	check(timed(), "計算の時間のログ");
}

// name は、動かすテスト。空なら全部
bool run(const wchar_t* path, const std::wstring& name) {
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
	setup_layers();

	// 本体と同じ順に呼ぶ
	static LOG_HANDLE logger{};
	logger.log = logger.info = logger.verbose = on_log;
	logger.warn = logger.error = on_log_error;
	static CACHE_HANDLE cache{};
	setup_cache(cache);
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

	g_object.num = 1;
	void* fluid = g_tables[0]->func_create(11);
	item<FILTER_ITEM_TRACK>(0, L"発生源1::Y")->value = 50.0;
	item<FILTER_ITEM_TRACK>(0, L"品質::待つ時間")->value = 60.0;  // 遅い所でも、途中で止まらないように

	bool found = false;
	const auto test = [&](const wchar_t* one, void (*body)(void*), int state) {
		if (!name.empty() && name != one) return;
		found = true;
		g_state = state;
		body(fluid);
		check(g_log_errors == 0, "エラーのログがない：" + narrow(one));
	};
	// 設定を続けて変えると短く待つので、書き出しにして、いつも最後まで計算させる
	test(L"play", test_play, EDIT_HANDLE::EDIT_STATE_EDIT);
	test(L"looks", test_looks, EDIT_HANDLE::EDIT_STATE_SAVE);
	test(L"presets", test_presets, EDIT_HANDLE::EDIT_STATE_SAVE);
	test(L"sources", test_sources, EDIT_HANDLE::EDIT_STATE_SAVE);
	test(L"moves", test_moves, EDIT_HANDLE::EDIT_STATE_SAVE);
	test(L"wait", test_wait, EDIT_HANDLE::EDIT_STATE_EDIT);
	test(L"layers", test_layers, EDIT_HANDLE::EDIT_STATE_EDIT);
	test(L"obstacles", test_obstacles, EDIT_HANDLE::EDIT_STATE_EDIT);
	test(L"motion", test_motion, EDIT_HANDLE::EDIT_STATE_EDIT);
	test(L"forces", test_forces, EDIT_HANDLE::EDIT_STATE_EDIT);
	test(L"remade", test_remade, EDIT_HANDLE::EDIT_STATE_EDIT);
	test(L"copied", test_copied, EDIT_HANDLE::EDIT_STATE_EDIT);
	test(L"groups", test_groups, EDIT_HANDLE::EDIT_STATE_EDIT);
	test(L"past", test_past, EDIT_HANDLE::EDIT_STATE_EDIT);
	test(L"times", test_times, EDIT_HANDLE::EDIT_STATE_EDIT);
	test(L"fluidize", test_fluidize, EDIT_HANDLE::EDIT_STATE_SAVE);
	test(L"around", test_around, EDIT_HANDLE::EDIT_STATE_SAVE);
	test(L"emit", test_emit, EDIT_HANDLE::EDIT_STATE_SAVE);
	check(found, "テストの名前");

	auto* const button = item<FILTER_ITEM_BUTTON>(0, L"品質::キャッシュを消す");
	button->callback2(&g_edit, nullptr, L"流体化", button->name);
	check(logged({ "消すキャッシュはありません" }), "まだ描かれていない「流体化」には、キャッシュがない");
	item<FILTER_ITEM_BUTTON>(0, L"品質::事前計算")->callback2(&g_edit, nullptr, L"流体化", L"品質::事前計算");
	check(logged({ "事前計算を始められない", "まだ描かれていません" }), "まだ描かれていない「流体化」は、事前計算できない");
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

// 引数：DLL [テストの名前] [--log]
int wmain(int argc, wchar_t** argv) {
	SetConsoleOutputCP(CP_UTF8);
	const bool log = argc > 2 && std::wcscmp(argv[argc - 1], L"--log") == 0;
	const bool ran = argc > 1 && run(argv[1], argc - (log ? 1 : 0) > 2 ? argv[2] : L"");
	if (!ran || g_failed || log)
		for (const auto& line : g_log) std::printf("%s\n", line.c_str());
	std::printf("%d ok, %d failed\n", g_passed, g_failed);
	return ran && g_failed == 0 ? 0 : 1;
}

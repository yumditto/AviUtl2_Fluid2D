// 偽の本体でプラグイン（DLL）を読み込み、登録・描画・診断が落ちずに動き、見込みどおりのログを出すかを見る
// 本物の AviUtl2 の動きを確かめる物ではない。GPUはソフトウェアの WARP を使う
#include <d3d11.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "core/alias.h"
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
std::wstring g_copied;	// 「まとめて調べる」がクリップボードに入れた物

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

#define EXPECT_LOG(...) check(logged({ __VA_ARGS__ }), std::string("ログにない：") + #__VA_ARGS__)

//----------------------------------------------------------------------
// 本体の画像（全部1色。大きさと色だけ持つ）

ComPtr<ID3D11Device> g_device;
ComPtr<ID3D11DeviceContext> g_context;
std::map<std::wstring, ComPtr<ID3D11Texture2D>> g_images;
ComPtr<ID3D11Texture2D> g_framebuffer;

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

Color center(ID3D11Texture2D* texture) {
	std::vector<uint16_t> pixels;
	int w = 0, h = 0;
	Color c{};
	if (!texture || !read_image(texture, pixels, w, h)) return c;
	for (size_t i = 0; i < 4; i++) c.v[i] = f2d::half_to_float(pixels[(static_cast<size_t>(h / 2) * static_cast<size_t>(w) + static_cast<size_t>(w / 2)) * 4 + i]);
	return c;
}

//----------------------------------------------------------------------
// 編集データ。「流体」はレイヤー0の 30〜149 フレーム、動画はレイヤー1。診断が置く物はその後ろに増える

constexpr int kWidth = 320, kHeight = 180, kStart = 30, kEnd = 149, kFps = 60;

struct Object {
	int64_t id;
	int layer, start, end;
	std::string alias;
	std::vector<std::wstring> effects;
	double progress(double object_frame) const { return object_frame / (end - start); }
};
std::map<int64_t, Object> g_objects;
int64_t g_next_id = 1;
std::string g_self_alias = "[Object]\r\nframe=30,149\r\n[Object.0]\r\neffect.name=流体\r\n";
const char* const kMovieAlias = "[Object]\r\nframe=30,149\r\n[Object.0]\r\neffect.name=動画ファイル\r\n再生位置=0.000,2.000,再生範囲,0\r\n再生速度=100.00\r\n"
								"ファイル=C:\\Users\\someone\\secret.mp4\r\n[Object.1]\r\neffect.name=標準描画\r\nX=0.0\r\n";

FILTER_PLUGIN_TABLE* g_tables[2] = {};
void (*g_state_event)(void*) = nullptr;
int g_state = EDIT_HANDLE::EDIT_STATE_EDIT;
int g_now = 0;	// シーンのフレーム
int g_revision = 0;
EDIT_INFO g_info{};
EDIT_SECTION g_edit{};
std::function<void(int)> g_draw_fluid;	// フレームを指定して「流体」を描く

OBJECT_HANDLE object_handle(int64_t id) { return reinterpret_cast<OBJECT_HANDLE>(static_cast<intptr_t>(id * 0x100)); }
EFFECT_HANDLE effect_handle(int64_t id, int index) { return reinterpret_cast<EFFECT_HANDLE>(static_cast<intptr_t>(id * 0x100 + index + 1)); }
Object* object_of(const void* handle) {
	const auto i = g_objects.find(reinterpret_cast<intptr_t>(handle) / 0x100);
	return i == g_objects.end() ? nullptr : &i->second;
}
size_t effect_index(EFFECT_HANDLE h) { return static_cast<size_t>(reinterpret_cast<intptr_t>(h) % 0x100 - 1); }
const Object* object_at(int layer, double frame) {
	for (const auto& [id, o] : g_objects)
		if (o.layer == layer && frame >= o.start && frame <= o.end) return &o;
	return nullptr;
}

int64_t add_object(const std::string& alias, int layer, int start, int length) {
	Object o{ g_next_id++, layer, start, start + length - 1, alias, {} };
	for (const auto& e : f2d::parse_alias(alias).effects) {
		std::wstring w(64, L'\0');
		w.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, e.name.c_str(), -1, w.data(), 64)) - 1);
		o.effects.push_back(w);
	}
	g_info.layer_max = std::max(g_info.layer_max, layer);
	const int64_t id = o.id;
	g_objects.emplace(id, std::move(o));
	return id;
}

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

double source_x(double object_frame) { return -300.0 + object_frame * 7.0; }

// 物の絵：値から大きさが決まる1色の絵
ComPtr<ID3D11Texture2D> picture(double value) { return create_image(std::max(static_cast<int>(value), 1), 20, { { 0.5f, 0.5f, 0.25f, 1.0f } }); }
double figure_value(double size) { return size; }
double text_value(double seconds) { return 10.0 + std::floor(seconds * 10.0) * 10.0; }	// 経った時間で文字が増える
double movie_value(double seconds) { return 20.0 + seconds * 60.0; }

void set_state(int state) {
	g_state = state;
	if (g_state_event) g_state_event(nullptr);
}

void setup_edit() {
	auto& e = g_edit;
	g_info.width = kWidth;
	g_info.height = kHeight;
	g_info.rate = kFps;
	g_info.scale = 1;
	e.info = &g_info;
	add_object(g_self_alias, 0, kStart, kEnd - kStart + 1);
	add_object(kMovieAlias, 1, kStart, kEnd - kStart + 1);
	e.get_object_alias = [](OBJECT_HANDLE h) -> LPCSTR {
		const Object* o = object_of(h);
		return !o ? nullptr : o->id == 1 ? g_self_alias.c_str() : o->alias.c_str();
	};
	e.get_object_layer_frame = [](OBJECT_HANDLE h) {
		const Object* o = object_of(h);
		return OBJECT_LAYER_FRAME{ o->layer, o->start, o->end };
	};
	e.get_effect_handle = [](OBJECT_HANDLE h, int i) -> EFFECT_HANDLE {
		const Object* o = object_of(h);
		return o && i < static_cast<int>(o->effects.size()) ? effect_handle(o->id, i) : nullptr;
	};
	e.get_effect_name = [](EFFECT_HANDLE h) -> LPCWSTR { return object_of(h)->effects[effect_index(h)].c_str(); };
	e.get_effect_type_flag = [](EFFECT_HANDLE h, int* type, int* flag) {
		*type = effect_index(h) == 0 ? EDIT_HANDLE::EFFECT_TYPE_INPUT : effect_index(h) == 1 ? EDIT_HANDLE::EFFECT_TYPE_OUTPUT : EDIT_HANDLE::EFFECT_TYPE_FILTER;
		*flag = EDIT_HANDLE::EFFECT_FLAG_VIDEO;
		return true;
	};
	e.get_effect_enable = [](EFFECT_HANDLE) { return true; };
	// フレーム番号はオブジェクトの先頭から数える（本物がどちらかは #4 で確かめる）
	e.get_effect_track_value = [](EFFECT_HANDLE h, LPCWSTR name, double frame, double* value) {
		const Object* o = object_of(h);
		if (o->id == 1) *value = std::wcscmp(name, L"発生源1::X") == 0 ? source_x(frame) : 1.0;
		else if (std::wcscmp(name, L"サイズ") == 0) *value = 100.0 + 200.0 * o->progress(frame);
		else *value = 0.0;	// 「再生範囲」は始めの値が返る（1回目の実機のログ）
		return true;
	};
	e.find_object = [](int layer, int frame) -> OBJECT_HANDLE {
		for (const auto& [id, o] : g_objects)
			if (o.layer == layer && o.end >= frame) return object_handle(id);
		return nullptr;
	};
	e.find_effect = [](OBJECT_HANDLE h, LPCWSTR) { return effect_handle(object_of(h)->id, 0); };
	e.create_object_from_alias = [](LPCSTR alias, int layer, int frame, int length) -> OBJECT_HANDLE {
		return object_at(layer, frame) ? nullptr : object_handle(add_object(alias, layer, frame, length));
	};
	e.delete_object = [](OBJECT_HANDLE h) { g_objects.erase(object_of(h)->id); };
	e.get_effect_data_value = [](EFFECT_HANDLE, LPCWSTR, void* data, int size) {
		if (data) std::memcpy(data, &g_revision, static_cast<size_t>(size));
		return static_cast<int>(sizeof(g_revision));
	};
	e.set_effect_data_value = [](EFFECT_HANDLE, LPCWSTR, void* data, int) {
		std::memcpy(&g_revision, data, sizeof(g_revision));
		return true;
	};
	e.set_cursor_layer_frame = [](int, int) { g_draw_fluid(kStart); };	 // 同じ位置でも描き直す（1回目の実機のログ）
	e.get_object_id = [](OBJECT_HANDLE h) { return object_of(h)->id; };
}

EDIT_HANDLE g_handle{};
bool g_scene_draws = true;	// rendering_scene_video で「流体」まで描かれるか
void setup_handle() {
	auto& h = g_handle;
	h.get_edit_state = [] { return g_state; };
	h.call_edit_section_param = [](void* param, void (*f)(void*, EDIT_SECTION*)) {
		f(param, &g_edit);
		return true;
	};
	h.rendering_scene_video = [](int frame, void* param, void (*done)(void*, int, const void*, int, int, int)) {
		if (g_scene_draws) g_draw_fluid(frame);
		const PIXEL_RGBA pixel(0, 0, 0, 255);
		done(param, frame, &pixel, 1, 1, 4);
		return true;
	};
	h.rendering_object_video = [](OBJECT_HANDLE, int frame, bool, void* param, void (*done)(void*, int, const void*, int, int, int)) {
		g_draw_fluid(frame);
		const PIXEL_RGBA pixel(0, 0, 0, 255);
		done(param, frame, &pixel, 1, 1, 4);
		return true;
	};
}

CACHE_HANDLE g_cache{};
unsigned char g_movie_pixels[4 * 4 * 4];
void setup_cache() {
	g_cache.get_video_file_info = [](LPCWSTR, VIDEO_INFO* info, int) {
		info->width = info->height = 4;
		info->frame_num = 100;
		info->total_time = 10.0;
		return true;
	};
	g_cache.get_video_file_cache_by_time = [](LPCWSTR, int, double time) {
		std::fill(std::begin(g_movie_pixels), std::end(g_movie_pixels), static_cast<unsigned char>(time * 10.0));
		return CACHE_FILE_IMAGE{ { [](void*) {}, nullptr }, g_movie_pixels, 4, 4, 16, INPUT_PIXEL_FORMAT::RGBA };
	};
}

//----------------------------------------------------------------------
// 描画

FILTER_PROC_VIDEO g_video{};
SCENE_INFO g_scene{};
OBJECT_INFO g_object{};
OBJECT_IMAGE_PARAM g_param{};

void setup_video() {
	auto& v = g_video;
	v.scene = &g_scene;
	v.object = &g_object;
	v.param = &g_param;
	v.edit = &g_edit;
	v.set_image_data = [](const PIXEL_RGBA*, int w, int h) { g_images[L"object"] = create_image(w, h, Color{}); };
	v.get_image_texture2d = [] { return image(L"object"); };
	v.get_framebuffer_texture2d = [] { return g_framebuffer.Get(); };
	v.get_output_image_param = [](OBJECT_HANDLE, double offset, OBJECT_IMAGE_PARAM* out, int) {
		*out = OBJECT_IMAGE_PARAM{};
		out->x = static_cast<float>(5.0 * (g_now + offset * kFps));
		out->sx = out->sy = out->sz = out->alpha = 1.0f;
		return true;
	};
	v.get_image_object = [](int layer, double offset) -> OBJECT_HANDLE {
		const Object* o = object_at(layer, std::round(g_now + offset * kFps));
		return o ? object_handle(o->id) : nullptr;
	};
	v.copy_image_resource = [](LPCWSTR dst, LPCWSTR src) {
		if (std::wcsncmp(src, L"layer:", 6) == 0) {
			const Object* o = object_at(std::wcstol(src + 6, nullptr, 10), g_now);
			if (!o) return false;
			const double seconds = static_cast<double>(g_now - o->start) / kFps;
			const std::wstring& name = o->effects[0];
			g_images[dst] = picture(name == L"図形"		? figure_value(100.0 + 200.0 * o->progress(g_now - o->start))
									: name == L"テキスト" ? text_value(seconds)
														  : movie_value(seconds));
			return true;
		}
		if (!image(src)) return false;
		int w = 0, h = 0;
		std::vector<uint16_t> pixels;
		read_image(image(src), pixels, w, h);
		g_images[dst] = create_image(w, h, center(image(src)));
		return true;
	};
	v.clear_image_resource = [](LPCWSTR name, PIXEL_RGBA c) {
		D3D11_TEXTURE2D_DESC d{};
		image(name)->GetDesc(&d);
		g_images[name] = create_image(static_cast<int>(d.Width), static_cast<int>(d.Height), { { c.r / 255.0f, c.g / 255.0f, c.b / 255.0f, c.a / 255.0f } });
		return true;
	};
	v.release_image_resource = [](LPCWSTR name) { return g_images.erase(name) != 0; };
	v.get_image_resource_size = [](LPCWSTR name, int* w, int* h) {
		if (!image(name)) return false;
		D3D11_TEXTURE2D_DESC d{};
		image(name)->GetDesc(&d);
		*w = static_cast<int>(d.Width);
		*h = static_cast<int>(d.Height);
		return true;
	};
	v.get_image_resource_data = [](LPCWSTR name, void* buffer, int width, int height, int, OUTPUT_PIXEL_FORMAT format) {
		int w = 0, h = 0;
		std::vector<uint16_t> pixels;
		if (!image(name) || !read_image(image(name), pixels, w, h) || w != width || h != height) return false;
		if (format == OUTPUT_PIXEL_FORMAT::HF64) {
			std::memcpy(buffer, pixels.data(), pixels.size() * 2);
			return true;
		}
		auto* out = static_cast<unsigned char*>(buffer);
		for (size_t i = 0; i < pixels.size(); i++) out[i] = static_cast<unsigned char>(std::clamp(f2d::half_to_float(pixels[i]), 0.0f, 1.0f) * 255.0f + 0.5f);
		return true;
	};
	v.set_image_resource_data = [](LPCWSTR name, const void* buffer, int w, int h, int, INPUT_PIXEL_FORMAT) {
		Color c{};
		for (size_t i = 0; i < 4; i++) c.v[i] = f2d::half_to_float(static_cast<const uint16_t*>(buffer)[i]);
		g_images[name] = create_image(w, h, c);
		return true;
	};
	v.exec_effect = [](LPCWSTR name, EFFECT_ITEM_PARAM* params, int num, LPCWSTR resource) {
		g_param.x = 12345.0f;  // 実行すると、今のオブジェクトの位置なども書きかわる
		std::map<std::wstring, double> values;
		for (int i = 0; i < num; i++) values[params[i].name] = std::atof(params[i].value);
		// 時間で変わる入力は、今描いているオブジェクトの経過時間で作られるとみなす
		const double seconds = static_cast<double>(g_now - kStart) / kFps;
		const std::wstring effect = name;
		if (effect == L"図形") g_images[resource] = picture(figure_value(values[L"サイズ"]));
		else if (effect == L"テキスト") g_images[resource] = picture(text_value(seconds));
		else if (effect == L"動画ファイル") g_images[resource] = picture(movie_value(values[L"再生位置"] + seconds * values[L"再生速度"] / 100.0));
		else return image(resource) != nullptr;
		return true;
	};
	v.draw_image_to_resource = [](LPCWSTR, LPCWSTR, float, float, float, float, float, float, float, float, float, float) { return true; };
	v.draw_poly_to_resource = [](LPCWSTR, VERTEX_TYPE, const void*, int num, LPCWSTR) { return num == 16; };
	v.get_group_matrix = [](DirectX::XMMATRIX*) { return true; };
	v.get_camera_mode = [] { return CAMERA_MODE::OFF; };
}

void set_frame(int frame, int layer, int64_t effect_id, void* userdata) {
	g_scene.width = kWidth;
	g_scene.height = kHeight;
	g_scene.rate = kFps;
	g_scene.scale = 1;
	g_now = frame;
	auto& o = g_object;
	o.id = layer + 1;
	o.effect_id = effect_id;
	o.frame_s = kStart;
	o.frame_e = kEnd;
	o.frame = frame - kStart;
	o.frame_total = kEnd - kStart + 1;
	o.layer = o.effect_layer = layer;
	o.origin_frame = frame;
	o.num = 1;
	o.handle = object_handle(1);
	o.effect_handle = effect_handle(1, 0);
	g_param = OBJECT_IMAGE_PARAM{};
	g_param.sx = g_param.sy = g_param.sz = g_param.alpha = 1.0f;
	g_video.userdata = userdata;
}

template <typename T>
T load(HMODULE dll, const char* name) {
	const auto f = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
	check(f != nullptr, std::string("関数がない：") + name);
	return f;
}

void press(int table, const wchar_t* button) {
	auto* b = item<FILTER_ITEM_BUTTON>(table, button);
	if (b) b->callback2(&g_edit, object_handle(1), g_tables[table]->name, button);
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
	g_framebuffer = create_image(kWidth, kHeight, Color{});
	setup_edit();
	setup_handle();
	setup_cache();
	setup_video();

	// 本体と同じ順に呼ぶ
	static LOG_HANDLE logger{};
	logger.log = logger.info = logger.verbose = on_log;
	logger.warn = logger.error = on_log_error;
	load<void (*)(LOG_HANDLE*)>(dll, "InitializeLogger")(&logger);
	load<void (*)(CACHE_HANDLE*)>(dll, "InitializeCache")(&g_cache);
	check(load<DWORD (*)()>(dll, "RequiredVersion")() == 2012200, "RequiredVersion");
	check(load<bool (*)(DWORD)>(dll, "InitializePlugin")(2012400), "InitializePlugin");
	check(load<COMMON_PLUGIN_TABLE* (*)()>(dll, "GetCommonPluginTable")() != nullptr, "GetCommonPluginTable");
	HOST_APP_TABLE app{};
	app.register_filter_plugin = [](FILTER_PLUGIN_TABLE* t) { g_tables[g_tables[0] ? 1 : 0] = t; };
	app.create_edit_handle = [] { return &g_handle; };
	app.register_event_listener = [](EVENT_TYPE type, void*, void (*f)(void*)) {
		if (type == EVENT_TYPE::CHANGE_EDIT_STATE) g_state_event = f;
	};
	load<void (*)(HOST_APP_TABLE*)>(dll, "RegisterPlugin")(&app);
	if (!g_tables[0] || !g_tables[1]) return false;
	check(std::wcscmp(g_tables[0]->name, L"流体") == 0 && std::wcscmp(g_tables[1]->name, L"流体化") == 0, "効果の名前");

	void* fluid = g_tables[0]->func_create(11);
	void* fluidize = g_tables[1]->func_create(12);
	auto* x = item<FILTER_ITEM_TRACK>(0, L"発生源1::X");
	item<FILTER_ITEM_TRACK>(0, L"診断::相手のレイヤー")->value = 2.0;	 // 画面の番号
	item<FILTER_ITEM_TRACK>(0, L"仕上げ::露出")->value = 4.0;
	bool drawn = true, same_place = true;
	g_draw_fluid = [&](int frame) {
		set_frame(frame, 0, 11, fluid);
		x->value = source_x(frame - kStart);
		drawn = g_tables[0]->func_proc_video(&g_video) && drawn;
		same_place = same_place && g_param.x == 0.0f;
	};

	// 再生：流体の出した絵が、そのまま流体化に入る
	set_state(EDIT_HANDLE::EDIT_STATE_PLAY);
	for (int frame = kStart; frame < kStart + 40; frame++) {
		g_object.flag = frame == kStart + 10 ? OBJECT_INFO::FLAG_GROUP_TARGET : 0;
		g_draw_fluid(frame);
		if (frame != kStart && frame != kStart + 39) continue;
		const Color c = center(image(L"object"));  // 発生源1の色（白）× 露出4
		check(c.v[0] == 4.0f && c.v[1] == 4.0f && c.v[2] == 4.0f && c.v[3] == 1.0f, "流体の色（1を超える明るさ）");
		D3D11_TEXTURE2D_DESC d{};
		image(L"object")->GetDesc(&d);
		check(d.Width == kWidth && d.Height == kHeight, "流体の大きさは画面と同じ");
		set_frame(frame, 0, 12, fluidize);
		g_object.width = kWidth;
		g_object.height = kHeight;
		ID3D11Texture2D* const before = image(L"object");
		check(g_tables[1]->func_proc_video(&g_video), "流体化を描けた");
		check(image(L"object") == before && center(before).v[0] == 4.0f, "流体化は素通し");
	}
	set_state(EDIT_HANDLE::EDIT_STATE_EDIT);
	EXPECT_LOG("本体の番号 2012400", "#17", "#18");
	EXPECT_LOG("診断 #1]", "残っている");
	EXPECT_LOG("診断 #1]", "直接書く", "できた");
	EXPECT_LOG("診断 #1]", "写す", "できた");
	EXPECT_LOG("診断 #2]", "同じ");
	EXPECT_LOG("診断 #3]", "再生中", "流体（", "描画 40 回：1つ先=39", "30-69");
	EXPECT_LOG("診断 #4]", "オブジェクト基準");
	EXPECT_LOG("診断 #4]", "一致 20 / 20");
	EXPECT_LOG("診断 #5]", "自分", "一致 20 / 20");
	EXPECT_LOG("診断 #5]", "グループ制御あり");
	EXPECT_LOG("診断 #12]", "320x180");
	EXPECT_LOG("診断 #14]", "1を超える明るさが届いている");
	EXPECT_LOG("診断 #16]", "流体 func_create", "=11");

	// 設定を変える
	g_self_alias += "色=ff0000\r\n";
	item<FILTER_ITEM_COLOR>(0, L"発生源1::色")->value.code = 0xff0000;
	g_draw_fluid(kStart + 39);
	EXPECT_LOG("診断 #10]", "値=変わった、文字列=変わった");
	check(center(image(L"object")).v[0] == 4.0f && center(image(L"object")).v[1] == 0.0f, "変えた色で描く");

	// まとめて調べる
	const auto examine = [&] {
		g_log.clear();
		const size_t objects = g_objects.size();
		press(0, L"診断::まとめて調べる");
		check(g_objects.size() == objects + 3, "確かめる物を3つ置く");
		const HWND window = FindWindowExW(HWND_MESSAGE, nullptr, L"Fluid2DDiagnostics", nullptr);
		check(window != nullptr, "診断の窓");
		for (int i = 0; i < 10; i++) SendMessageW(window, WM_TIMER, 1, 0);	// 時間を待たずに進める
		check(g_objects.size() == objects, "置いた物を片付けた");
		EXPECT_LOG("診断 #4] get_effect_track_value のフレーム番号：オブジェクト基準");
		EXPECT_LOG("診断 #6] 図形の過去の位置", "一致 30 / 30", "読めない 0");
		EXPECT_LOG("診断 #6] 先に終わる図形", "見つかった", "読めた（描いたときとの差 0.00）");
		EXPECT_LOG("診断 #8] 図形：今の値で作る → 今の絵のまま", "フィルタ効果 1 / 1");
		EXPECT_LOG("診断 #8] 図形：10フレーム前の値で作る → 過去の絵になった");
		EXPECT_LOG("診断 #8] 1文字ずつ出る文字：10フレーム前の値で作る");
		EXPECT_LOG("診断 #8] 相手のレイヤー：10フレーム前の値で作る → 今の絵のまま");
		EXPECT_LOG("診断 #8] 相手のレイヤー：同じ秒と、再生速度0を渡す → 過去の絵になった");
		EXPECT_LOG("診断 #8]", "動画ファイル：", "(ファイル).mp4");
		EXPECT_LOG("診断 #9]", "読めた 15");
		EXPECT_LOG("診断 #11]", "描かれた回数 1");
		EXPECT_LOG("診断 #16]", "入れ物 1 個、変える前の入れ物を使い続けた");
		EXPECT_LOG("結果をコピーしました");
		check(!logged({ "someone" }), "ログにファイルのパスを出さない");
	};
	examine();
	EXPECT_LOG("診断 #7] シーン全体", "受け付け 90");
	check(center(image(L"object")).v[0] == 0.0f && center(image(L"object")).v[1] == 1.0f, "終わった印の緑");
	if (OpenClipboard(nullptr)) {
		if (const HANDLE h = GetClipboardData(CF_UNICODETEXT)) g_copied = static_cast<const wchar_t*>(GlobalLock(h));
		CloseClipboard();
	}
	check(g_copied.find(L"本体の番号 2012400") != std::wstring::npos && g_copied.find(L"「まとめて調べる」を終わる") != std::wstring::npos, "コピーした中身");
	// シーン全体では描かれないときは、自分のオブジェクトだけを描かせる
	g_scene_draws = false;
	examine();
	EXPECT_LOG("診断 #7] 自分のオブジェクト", "受け付け 90");
	g_draw_fluid(kStart);
	check(center(image(L"object")).v[0] == 4.0f, "次に描かれると元の色に戻る");
	g_log.clear();

	// 参照フレーム、書き出し、位置の打ち消し
	g_scene.flag = SCENE_INFO::FLAG_REFERENCE_FRAME;
	g_draw_fluid(kStart + 39);
	g_scene.flag = 0;
	EXPECT_LOG("診断 #13]", "参照フレーム");
	set_state(EDIT_HANDLE::EDIT_STATE_SAVE);
	for (int frame = kStart; frame < kStart + 20; frame++) g_draw_fluid(frame);
	set_state(EDIT_HANDLE::EDIT_STATE_EDIT);
	EXPECT_LOG("診断 #3]", "書き出し中", "描画 20 回");
	EXPECT_LOG("診断 #10]", "書き出し中も読めた");
	item<FILTER_ITEM_CHECK>(1, L"診断::位置を打ち消す")->value = true;
	set_frame(kStart, 0, 12, fluidize);
	g_object.width = g_object.height = 100;
	check(g_tables[1]->func_proc_video(&g_video) && g_param.x == -150.0f, "位置を打ち消す");
	EXPECT_LOG("診断 #15]", "枠=できた");

	check(drawn, "流体を描けた");
	check(same_place, "診断のあとも、今のオブジェクトの位置は元のまま");
	check(g_log_errors == 0, "エラーのログがない");

	g_tables[1]->func_destroy(12, fluidize);
	g_tables[0]->func_destroy(11, fluid);
	load<void (*)()>(dll, "UninitializePlugin")();
	check(FindWindowExW(HWND_MESSAGE, nullptr, L"Fluid2DDiagnostics", nullptr) == nullptr, "窓を片付けた");
	FreeLibrary(dll);
	return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
	SetConsoleOutputCP(CP_UTF8);
	const bool ran = argc > 1 && run(argv[1]);
	if (!ran || g_failed || (argc > 2 && std::wcscmp(argv[2], L"--log") == 0)) {
		std::printf("%s\n", narrow(g_copied).c_str());
		for (const auto& line : g_log) std::printf("%s\n", line.c_str());
	}
	std::printf("%d ok, %d failed\n", g_passed, g_failed);
	return ran && g_failed == 0 ? 0 : 1;
}

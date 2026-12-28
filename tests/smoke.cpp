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

void setup_video() {
	auto& v = g_video;
	v.scene = &g_scene;
	v.object = &g_object;
	v.param = &g_param;
	v.edit = &g_edit;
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
	g_object.effect_id = 11 + table;
	g_object.frame_s = kStart;
	g_object.frame_e = kEnd;
	g_object.frame = scene_frame - kStart;
	g_object.frame_total = kEnd - kStart + 1;
	g_object.width = kWidth;
	g_object.height = kHeight;
	g_param.sx = g_param.sy = g_param.sz = g_param.alpha = 1.0f;
	g_video.userdata = userdata;
	check(g_tables[table]->func_proc_video(&g_video), "描けた");
	return values(image(L"object"));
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
	load<void (*)(HOST_APP_TABLE*)>(dll, "RegisterPlugin")(&app);
	if (!g_tables[0] || !g_tables[1]) return false;
	check(std::wcscmp(g_tables[0]->name, L"流体") == 0 && std::wcscmp(g_tables[1]->name, L"流体化") == 0, "効果の名前");

	void* fluid = g_tables[0]->func_create(11);
	item<FILTER_ITEM_TRACK>(0, L"発生源1::Y")->value = 50.0;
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
	check(last[source] > 0.9f && last[source + 3] > 0.9f && last[3] == 0.0f, "発生源に煙があり、隅は透明");
	check(played.begin()->second != last, "時間がたつと変わる");
	check(logged({ "計算の時間", "320x180", "分割 1" }), "計算の時間のログ");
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

	item<FILTER_ITEM_BUTTON>(0, L"品質::キャッシュを消す")->callback2(&g_edit, nullptr, g_tables[0]->name, L"品質::キャッシュを消す");
	check(logged({ "キャッシュを消す", "まだ動きません" }), "ボタンのログ");
	check(g_log_errors == 0, "エラーのログがない");

	g_tables[0]->func_destroy(11, fluid);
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

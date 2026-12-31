#include "selfcheck.h"

#include <d3d11.h>
#include <dxgi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "core/half.h"
#include "log.h"
#include "message_window.h"
#include "sim/readback.h"
#include "sim/simulation.h"

namespace f2d::selfcheck {

namespace {

using namespace f2d::sim;

constexpr wchar_t kClass[] = L"Fluid2DSelfCheck";
std::atomic<bool> g_stop = false, g_done = false;
std::thread g_thread;
HWND g_window = nullptr;
std::mutex g_mutex;	 // g_lines を守る
std::vector<std::wstring> g_lines;

// ログは、メインスレッドの時計から出す
template <typename... Args>
void say(const wchar_t* format, Args... args) {
	wchar_t line[1024] = {};
	std::swprintf(line, std::size(line), format, args...);
	const std::lock_guard lock(g_mutex);
	g_lines.push_back(line);
}
// テスト用：環境変数 F2D_CHECK が off なら動かさない。quick なら、小さい画面で短く動かす
bool asked(const wchar_t* value) {
	wchar_t text[16] = {};
	return GetEnvironmentVariableW(L"F2D_CHECK", text, static_cast<DWORD>(std::size(text))) != 0 && std::wcscmp(text, value) == 0;
}
bool quick() { return asked(L"quick"); }

// 文字の代わりの、縦横の細い線でできた絵
bool make_picture(Device& device, Pictures& pictures, std::wstring& error) {
	constexpr UINT w = 600, h = 200;
	std::vector<uint16_t> pixels(w * h * 4);
	const uint16_t one = float_to_half(1.0f);
	for (UINT y = 0; y < h; y++)
		for (UINT x = 0; x < w; x++) {
			const UINT u = x % 150, v = y;
			const bool on = u > 10 && u < 140 && v > 20 && v < 180 && ((u > 60 && u < 80) || (v > 40 && v < 58) || (v > 100 && v < 118) || (u + v > 200 && u + v < 220));
			if (on) std::fill_n(&pixels[(y * w + x) * 4], 4, one);
		}
	Device::Texture image;
	if (!device.create_texture(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, image, error)) return false;
	device.context()->UpdateSubresource(image.texture.Get(), 0, nullptr, pixels.data(), w * 8, 0);
	return pictures.add(device, 1, image.texture.Get(), Channel::Alpha, 1.0, 0, error);
}

using Values = Fingerprint::Values;
constexpr int kState = Fingerprint::kOpen * Fingerprint::kAcross * Fingerprint::kAcross;
bool differs(const Values& a, const Values& b, int part) {
	const int n = Fingerprint::kAcross * Fingerprint::kAcross;
	return !std::equal(a.gpu.begin() + part * n, a.gpu.begin() + (part + 1) * n, b.gpu.begin() + part * n);
}

struct Test {
	const wchar_t* name;
	int variant;
};

// 1つのやり方を seconds 秒ためす
bool run_test(Device& device, Pictures* pictures, Solver& solver, const Record& record, const std::vector<FluidState>& inputs, int first, const Test& test, double seconds, std::wstring& error) {
	const Grid& grid = solver.grid();
	const int count = static_cast<int>(inputs.size());
	solver.variant = test.variant;
	solver.smoke_clock = {};
	std::vector<FluidState> outs(static_cast<size_t>(count)), ring(8);
	for (auto& s : outs)
		if (!s.create(device, grid, error)) return false;
	for (auto& s : ring)
		if (!s.create(device, grid, error)) return false;
	Fingerprint print;
	print.keep_raw = true;
	Pacer pacer;
	const auto step = [&](int i, const FluidState& to, int tag) {
		if (!solver.use(device, record.setup, record.at(first + i + 1), first + i + 1, pictures, error)) return false;
		solver.step_frame(device, inputs[static_cast<size_t>(i)], to);
		print.add(device, tag, to, &solver);
		pacer.submit(device);
		return true;
	};
	std::vector<Values> before(static_cast<size_t>(count));
	std::vector<std::map<std::vector<uint32_t>, int>> kinds(static_cast<size_t>(count));
	const auto note = [&](int i, const Values& v) { kinds[static_cast<size_t>(i)][std::vector<uint32_t>(v.gpu.begin(), v.gpu.begin() + kState)]++; };
	for (int i = 0; i < count; i++)
		if (!step(i, outs[static_cast<size_t>(i)], i)) return false;
	print.collect(device, true);
	for (auto& [i, v] : print.raw) {
		before[static_cast<size_t>(i)] = v;
		note(i, v);
	}
	print.raw.clear();

	double ms_sum = 0.0;
	int ms_count = 0, shown = 0;
	long long runs = 0, bad[3] = {}, silent = 0;
	const auto take = [&] {
		for (auto& [tag, v] : print.raw) {
			const int i = tag / 8;
			const Values& b = before[static_cast<size_t>(i)];
			note(i, v);
			runs++;
			bool any = false;
			for (int part = 0; part < 3; part++)
				if (differs(v, b, part)) {
					bad[part]++;
					any = true;
				}
			if (!any || shown >= 3) continue;
			shown++;
			for (int part = 0; part < 3; part++) {
				if (!differs(v, b, part)) continue;
				const auto texture = [&](const FluidState& s) { return part == 0 ? s.velocity.texture.Get() : part == 1 ? s.heat.texture.Get() : s.smoke.texture.Get(); };
				Pixels now, old;
				if (!read_texture(device, texture(ring[static_cast<size_t>(tag % 8)]), now, error) || !read_texture(device, texture(outs[static_cast<size_t>(i)]), old, error)) return false;
				int many = 0, left = 1 << 30, right = -1, top = 1 << 30, bottom = -1;
				float most = 0.0f, was = 0.0f, is = 0.0f;
				int mx = 0, my = 0;
				for (UINT y = 0; y < now.height; y++)
					for (UINT x = 0; x < now.width; x++) {
						bool here = false;
						for (UINT c = 0; c < now.channels; c++) {
							const float p = old.at(x, y, c), q = now.at(x, y, c);
							if (std::memcmp(&p, &q, 4) == 0) continue;
							here = true;
							if (std::abs(p - q) >= most) most = std::abs(p - q), was = p, is = q, mx = static_cast<int>(x), my = static_cast<int>(y);
						}
						if (!here) continue;
						many++;
						left = std::min(left, static_cast<int>(x));
						right = std::max(right, static_cast<int>(x));
						top = std::min(top, static_cast<int>(y));
						bottom = std::max(bottom, static_cast<int>(y));
					}
				if (many == 0) silent++;
				say(L"   %d フレーム目の%ls：%d 画素（横 %d〜%d、縦 %d〜%d）。いちばん違う所 (%d, %d) %.7g → %.7g", first + i + 1, part == 0 ? L"流速" : part == 1 ? L"熱" : L"煙", many, left, right, top, bottom, mx, my, was, is);
			}
		}
		print.raw.clear();
		return true;
	};
	const auto begin = std::chrono::steady_clock::now();
	const auto passed = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count(); };
	for (int n = 0; passed() < seconds && !g_stop; n++) {
		const int i = n % count, slot = n % 8;
		if (n % 4 == 0) print.collect(device, true);	 // 使い回す前に、答えを受け取っておく
		else print.collect(device);
		if (!take()) return false;
		if (!step(i, ring[static_cast<size_t>(slot)], i * 8 + slot)) return false;
		for (double ms = 0.0; solver.smoke_clock.take(device, ms); ms_count++) ms_sum += ms;
	}
	const double took = passed();
	print.collect(device, true);
	if (!take()) return false;
	// 同じフレームの答えが、何通りあったか
	size_t most_kinds = 0;
	long long odd = 0;
	for (const auto& k : kinds) {
		int top = 0, all = 0;
		for (const auto& [v, c] : k) {
			top = std::max(top, c);
			all += c;
		}
		most_kinds = std::max(most_kinds, k.size());
		odd += all - top;
	}
	say(L"%ls：%lld フレーム中、違った数 %lld（煙 %lld・熱 %lld・流速 %lld）、少数派 %lld、答えの種類 %d まで、煙の計算 1回 %.3f ms、1フレーム %.2f ms%ls", test.name, runs, std::max({ bad[0], bad[1], bad[2] }), bad[2], bad[1], bad[0], odd,
		static_cast<int>(most_kinds), ms_count ? ms_sum / ms_count : 0.0, runs ? took * 1000.0 / static_cast<double>(runs) : 0.0, silent ? L"（読み返すと同じ物があった）" : L"");
	return true;
}

bool everything(double seconds, std::wstring& error) {
	ComPtr<ID3D11Device> d3d;
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
	HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, &level, 1, D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
	if (FAILED(hr)) {
		error = hr_text(L"D3D11CreateDevice", hr);
		return false;
	}
	ComPtr<IDXGIDevice> dxgi;
	ComPtr<IDXGIAdapter> adapter;
	if (SUCCEEDED(d3d.As(&dxgi)) && SUCCEEDED(dxgi->GetAdapter(&adapter))) {
		DXGI_ADAPTER_DESC d{};
		adapter->GetDesc(&d);
		LARGE_INTEGER v{};
		adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &v);
		say(L"GPU：%ls、ドライバー %d.%d.%d.%d", d.Description, HIWORD(v.HighPart), LOWORD(v.HighPart), HIWORD(v.LowPart), LOWORD(v.LowPart));
	}
	Device device;
	if (!device.attach(d3d.Get(), error)) return false;
	const StateScope scope(device);
	Pictures pictures;
	if (!make_picture(device, pictures, error)) return false;

	Record record;
	record.setup.rate = 30;
	record.setup.preroll = 0.0;
	if (quick()) {
		record.setup.width = 480;
		record.setup.height = 270;
	}
	record.setup.solid = true;
	FrameParams p;
	p.sources[0].y = quick() ? 75.0f : 300.0f;
	p.obstacles[0].kind = ObstacleKind::Layer;
	p.obstacles[0].picture = 1;
	p.obstacles[0].body = 1;
	p.obstacles[0].width = p.obstacles[0].height = quick() ? 0.25f : 1.0f;
	record.frames = { p };
	Record plain = record;
	plain.setup.solid = false;
	plain.frames[0].obstacles[0] = {};
	const int first = quick() ? 0 : 100, count = quick() ? 2 : 16;
	const Test tests[] = { { L"A 今のまま", 0 }, { L"B 厳密な計算", 1 }, { L"C 配列なし", 2 }, { L"D 2つに分ける", 3 }, { L"E 1回ごとに待つ", 4 }, { L"F 今のまま、もう一度", 0 } };
	const auto with_record = [&](const Record& r, const Test* begin, const Test* end) {
		const Grid grid = make_grid(r.setup);
		const auto solver = Solver::make_for_check(device, grid, error);
		if (!solver) return false;
		std::vector<FluidState> inputs(static_cast<size_t>(count));
		for (auto& s : inputs)
			if (!s.create(device, grid, error)) return false;
		FluidState now[2];
		for (auto& s : now)
			if (!s.create(device, grid, error)) return false;
		now[0].clear(device);
		Pacer pacer;
		solver->variant = 0;
		for (int f = 0; f < first + count && !g_stop; f++) {
			if (f >= first) inputs[static_cast<size_t>(f - first)].copy_from(device, now[f % 2]);
			if (!solver->use(device, r.setup, r.at(f + 1), f + 1, &pictures, error)) return false;
			solver->step_frame(device, now[f % 2], now[(f + 1) % 2]);
			pacer.submit(device);
		}
		for (const Test* t = begin; t != end && !g_stop; t++)
			if (!run_test(device, &pictures, *solver, r, inputs, first, *t, seconds, error)) return false;
		return true;
	};
	if (!with_record(record, std::begin(tests), std::end(tests))) return false;
	const Test last[] = { { L"G 障害物なし", 0 } };
	if (!with_record(plain, std::begin(last), std::end(last))) return false;
	if (FAILED(device.removed_reason())) say(L"GPUが止まった：%ls", hr_text(L"", device.removed_reason()).c_str());
	return true;
}


void flush_lines() {
	std::vector<std::wstring> lines;
	{
		const std::lock_guard lock(g_mutex);
		lines.swap(g_lines);
	}
	for (const auto& l : lines) log::info(L"%ls", l.c_str());
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
	if (message != WM_TIMER) return DefWindowProcW(window, message, wparam, lparam);
	flush_lines();
	if (!g_done) return 0;
	KillTimer(window, 1);
	flush_lines();
	if (g_thread.joinable()) g_thread.join();
	return 0;
}

} // namespace

void start() {
	if (asked(L"off")) return;
	if (g_thread.joinable()) return log::info(L"確認は、もう動いています");
	if (!g_window) g_window = create_message_window(kClass, window_proc);
	if (!g_window) return log::error(L"確認を始められない");
	log::info(L"確認を始めた（1〜2分）。「確認が終わった」の行が出るまで、そのまま待ってください");
	g_done = false;
	SetTimer(g_window, 1, 200, nullptr);
	// 本体とは別のデバイスで動かす
	g_thread = std::thread([] {
		std::wstring error;
		try {
			if (!everything(quick() ? 0.5 : 10.0, error)) say(L"確認に失敗：%ls", error.c_str());
		} catch (const std::exception& e) {
			say(L"確認に失敗：%hs", e.what());
		}
		say(L"確認が終わった。ここまでの [Fluid2D] の行を、スレッドに貼り付けてください");
		g_done = true;
	});
}

void stop() {
	g_stop = true;
	if (g_thread.joinable()) g_thread.join();
	if (!g_window) return;
	KillTimer(g_window, 1);
	destroy_message_window(g_window, kClass);
	g_window = nullptr;
}

} // namespace f2d::selfcheck

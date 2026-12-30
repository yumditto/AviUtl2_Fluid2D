// 計算シェーダーのテスト。GPUのない所でも動くように、ソフトウェアのデバイス（WARP）を使う
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "sim/look.h"
#include "sim/pool.h"
#include "sim/readback.h"
#include "sim/simulation.h"
#include "sim/state_check.h"

using namespace f2d;
using namespace f2d::sim;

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

bool ok(bool done, const std::wstring& error) {
	if (!done) std::fprintf(stderr, "%ls\n", error.c_str());
	return done;
}

ComPtr<ID3D11Device> create_device() {
	ComPtr<ID3D11Device> device;
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
	const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device, nullptr, nullptr);
	if (FAILED(hr)) std::fprintf(stderr, "%ls\n", hr_text(L"D3D11CreateDevice", hr).c_str());
	return device;
}

ComPtr<ID3D11Texture2D> create_image(ID3D11Device* device, UINT width, UINT height, UINT bind) {
	D3D11_TEXTURE2D_DESC d{};
	d.Width = width;
	d.Height = height;
	d.MipLevels = d.ArraySize = 1;
	d.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;	// 本体のオブジェクトの画像と同じ形式
	d.SampleDesc.Count = 1;
	d.BindFlags = bind;
	ComPtr<ID3D11Texture2D> t;
	device->CreateTexture2D(&d, nullptr, &t);
	return t;
}

Pixels read(Device& device, const Device::Texture& t) {
	Pixels p;
	std::wstring error;
	CHECK(ok(read_texture(device, t.texture.Get(), p, error), error));
	return p;
}

// 小さい画面の設定（速く終わるように）
Record small_record() {
	Record r;
	r.setup.width = 320;
	r.setup.height = 240;
	r.setup.preroll = 0.0;
	r.frames[0].source.y = 80.0;
	return r;
}

struct Saved {
	std::vector<float> velocity, heat, smoke;
	bool operator==(const Saved&) const = default;
};
Saved save(Device& device, const Simulation& s) { return { read(device, s.state().velocity).values, read(device, s.state().heat).values, read(device, s.state().smoke).values }; }

// 計算し直したフレームが、どれも前と同じだったか（プラグインが実機で出す数と同じ物）
bool all_same(Device& device, Simulation& s, long long least) {
	s.fingerprint().collect(device, true);
	const auto& r = s.fingerprint().report();
	if (r.compared < least || r.different) std::fprintf(stderr, "比べた数 %lld、違った数 %lld\n", r.compared, r.different);
	return r.compared >= least && r.different == 0;
}

double rms(const std::vector<double>& v) {
	double sum = 0.0;
	for (const double x : v) sum += x * x;
	return std::sqrt(sum / static_cast<double>(v.size()));
}

// 圧力計算後の残り（右辺に対する割合）
void test_pressure(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	const struct {
		int width, height;
		double cell;
	} screens[] = { { 1920, 1080, 2.0 }, { 512, 512, 1.0 }, { 1080, 1920, 4.0 }, { 1500, 100, 2.0 }, { 37, 20, 1.0 } };
	for (const auto& s : screens) {
		const Grid g = make_grid(s.width, s.height, s.cell, 1.0);
		Multigrid m;
		CHECK(ok(m.prepare(device, g, error), error));
		// 細かいでたらめと、大きな山と谷を混ぜた右辺
		std::mt19937 random(1);
		std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
		std::vector<float> right(static_cast<size_t>(g.nx) * static_cast<size_t>(g.ny));
		for (int y = 0; y < g.ny; y++)
			for (int x = 0; x < g.nx; x++)
				right[static_cast<size_t>(y * g.nx + x)] = noise(random) + 2.0f * std::sin(6.0f * static_cast<float>(x) / static_cast<float>(g.nx)) * std::cos(5.0f * static_cast<float>(y) / static_cast<float>(g.ny));
		device.context()->UpdateSubresource(m.right().texture.Get(), 0, nullptr, right.data(), static_cast<UINT>(g.nx) * 4, 0);
		double left_over[3] = {};
		for (int cycles = 1; cycles <= 3; cycles++) {
			m.solve(device, cycles);
			const Pixels p = read(device, m.pressure());
			std::vector<double> residual, source;
			for (int y = 0; y < g.ny; y++) {
				for (int x = 0; x < g.nx; x++) {
					const double here = p.at(static_cast<UINT>(x), static_cast<UINT>(y));
					const auto side = [&](int nx, int ny) {	 // 端の外は、内側の逆の値
						return nx < 0 || ny < 0 || nx >= g.nx || ny >= g.ny ? -here : static_cast<double>(p.at(static_cast<UINT>(nx), static_cast<UINT>(ny)));
					};
					const double f = right[static_cast<size_t>(y * g.nx + x)];
					residual.push_back(side(x - 1, y) + side(x + 1, y) + side(x, y - 1) + side(x, y + 1) - 4.0 * here - f);
					source.push_back(f);
				}
			}
			left_over[cycles - 1] = rms(residual) / rms(source);
		}
		std::printf("圧力の残り：升目 %dx%d（%d 段）Vサイクル1回 %.3f%%、2回 %.3f%%、3回 %.4f%%\n", g.nx, g.ny, g.levels, left_over[0] * 100.0, left_over[1] * 100.0,
					left_over[2] * 100.0);
		CHECK(left_over[Multigrid::kCycles - 1] < 0.01);
	}
}

double divergence_rms(const Pixels& v) {
	std::vector<double> d;
	for (UINT y = 0; y + 1 < v.height; y++)
		for (UINT x = 0; x + 1 < v.width; x++) d.push_back(static_cast<double>(v.at(x + 1, y, 0)) - v.at(x, y, 0) + v.at(x, y + 1, 1) - v.at(x, y, 1));
	return rms(d);
}

// 実際の流れで、圧力を引いたあとの出入りの差が小さいか。熱い所が上るか、左右で同じか
void test_plume(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	Simulation s;
	const Record params = small_record();
	CHECK(ok(s.advance(device, params, 40, error), error));  // もっと進めると、わずかな差から自然に左右へ揺れ始める
	CHECK(s.computed() == 40);
	const Pixels before = read(device, s.solver().forced(device, s.state())), after = read(device, s.solver().flow());
	const double ratio = divergence_rms(after) / divergence_rms(before);
	std::printf("実際の流れ：圧力を引いたあとの出入りの差 %.3f%%\n", ratio * 100.0);
	CHECK(ratio < 0.01);

	const Pixels heat = read(device, s.state().heat);
	double sum = 0.0, height = 0.0, difference = 0.0;
	for (UINT y = 0; y < heat.height; y++) {
		for (UINT x = 0; x < heat.width; x++) {
			sum += heat.at(x, y);
			height += heat.at(x, y) * y;
			difference = std::max(difference, static_cast<double>(std::abs(heat.at(x, y) - heat.at(heat.width - 1 - x, y))));
		}
	}
	const Grid& g = s.solver().grid();
	const double source_y = g.top + (params.setup.height * 0.5 + params.at(40).source.y) / g.cell;
	std::printf("熱の真ん中は、発生源より %.0f px 上。左右の差の最大 %.4f\n", (source_y - height / sum) * g.cell, difference);
	CHECK(sum > 0.0 && height / sum < source_y - 10.0);
	CHECK(difference < 0.05);
}

// 同じフレームは、どの順番で計算しても1ビットも違わない
void test_order(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	Record params = small_record();
	params.setup.preroll = 0.1;
	constexpr int kFrames = 24;
	std::vector<Saved> forward;
	Simulation a;
	for (int f = 0; f <= kFrames; f++) {
		CHECK(ok(a.advance(device, params, f, error), error));
		forward.push_back(save(device, a));
	}
	CHECK(a.computed() == kFrames + 6);
	CHECK(forward[5] != forward[6]);
	Simulation b;
	bool same = true;
	for (const int f : { 24, 23, 11, 10, 9, 0, 17, 17, 3, 24 }) {
		CHECK(ok(b.advance(device, params, f, error), error));
		same = same && save(device, b) == forward[static_cast<size_t>(f)];
	}
	CHECK(same && b.computed() == kFrames + 6);	 // 残っている状態は、計算し直さない
	// 設定を変えて戻しても同じ
	Record other = params;
	other.frames[0].buoyancy = 3.0;
	CHECK(ok(b.advance(device, other, 24, error), error));
	CHECK(save(device, b) != forward[24]);
	CHECK(ok(b.advance(device, params, 24, error), error));
	CHECK(save(device, b) == forward[24]);
}

// 発生源が動く、100フレームの設定。30fps なので1フレームを2回に分ける。画面は、たくさん計算できるように小さくする
Record moving_record() {
	Record r;
	r.setup.width = 160;
	r.setup.height = 120;
	r.setup.rate = 30;
	r.setup.preroll = 0.2;
	r.frames[0].source.y = 40.0;
	r.frames[0].source.size = 20.0;
	r.frames.resize(100, r.frames[0]);
	for (int i = 0; i < 100; i++) r.frames[static_cast<size_t>(i)].source.x = i - 50.0;
	return r;
}
double state_bytes(const Record& r) { return static_cast<double>(FluidState::bytes(make_grid(r.setup.width, r.setup.height, r.setup.cell, r.setup.texel))); }

// 控えの間隔と置き場所の大きさを変えても、同じフレームは1ビットも違わない
void test_cache(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	const auto record = std::make_shared<const Record>(moving_record());
	const double size = state_bytes(*record);
	const int frames[] = { 95, 94, 61, 60, 31, 95, 7, 0, 95 };
	std::map<int, Saved> right;
	const struct {
		CacheLimits limits;
		size_t most_vram, most_memory;
	} cases[] = {
		{ {}, 1000, 1000 },						   // 全部残る
		{ { 1, size * 4, size * 200 }, 4, 200 },   // 控えを毎フレーム
		{ { 7, size * 4, size * 200 }, 4, 200 },
		{ { 30, size * 5.5, size * 200 }, 5, 200 },
		{ { 300, size * 3, size * 200 }, 3, 200 },
		{ { 5, size * 8, size * 6 }, 8, 6 },	   // メモリがあふれて、間隔が広がる
		{ { 5, size * 12, 0.0 }, 12, 0 },		   // メモリを使わない
		{ { 0, 0.0, 0.0 }, 2, 0 },				   // いちばん少ない
	};
	for (const auto& c : cases) {
		Simulation s;
		bool same = true;
		for (const int f : frames) {
			CHECK(ok(s.advance(device, record, f, c.limits, error), error));
			const auto [i, added] = right.try_emplace(f, save(device, s));
			if (!added) same = same && save(device, s) == i->second;
			CHECK(s.cached().vram().size() <= c.most_vram && s.cached().memory().size() <= c.most_memory);
		}
		std::printf("控え：間隔 %3d、VRAM %2d、メモリ %3d → 計算した数 %lld\n", c.limits.interval, static_cast<int>(s.cached().vram().size()), static_cast<int>(s.cached().memory().size()), s.computed());
		CHECK(same);
		CHECK(all_same(device, s, s.computed() - 101));	 // 始まる前の6 ＋ 95
	}
}

// 途中のフレームから設定を変えたら、それより前は計算し直さない
void test_change(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	const Record moving = moving_record();
	const auto record = std::make_shared<const Record>(moving);
	const double size = state_bytes(moving);
	const CacheLimits tight{ 10, size * 6, size * 100 };
	Simulation s;
	CHECK(ok(s.advance(device, record, 95, tight, error), error));
	const Saved original = save(device, s);
	Record later = moving;
	for (int i = 63; i < 100; i++) later.frames[static_cast<size_t>(i)].source.heat = 4.0;
	const auto changed = std::make_shared<const Record>(later);
	long long before = s.computed();
	CHECK(ok(s.advance(device, changed, 62, tight, error), error));
	CHECK(s.computed() - before == 2 && save(device, s) == [&] {
		Simulation straight;
		CHECK(ok(straight.advance(device, record, 62, {}, error), error));
		return save(device, straight);
	}());
	before = s.computed();
	CHECK(ok(s.advance(device, changed, 95, tight, error), error));
	CHECK(s.computed() - before == 33 && save(device, s) != original);
	Simulation fresh;
	CHECK(ok(fresh.advance(device, changed, 95, {}, error), error));
	CHECK(save(device, s) == save(device, fresh));
	CHECK(all_same(device, s, 0));

	// 消すと始めから計算し直し、前と同じ結果になる
	before = s.computed();
	s.clear();
	CHECK(s.cached().vram().size() == 0 && s.cached().memory().size() == 0);
	CHECK(ok(s.advance(device, changed, 95, tight, error), error));
	CHECK(s.computed() - before == 101 && all_same(device, s, 101));

	// 圧力の表示も、描く順番で変わらない
	Look look;
	const auto image = create_image(d3d, 160, 120, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
	Pixels first, again;
	CHECK(ok(fresh.advance(device, changed, 40, {}, error), error));
	CHECK(look.draw(device, fresh.solver(), fresh.state(), View::Pressure, LookParams{}, image.Get(), error) && read_texture(device, image.Get(), first, error));
	CHECK(ok(fresh.advance(device, changed, 90, {}, error), error) && ok(fresh.advance(device, changed, 40, {}, error), error));
	CHECK(look.draw(device, fresh.solver(), fresh.state(), View::Pressure, LookParams{}, image.Get(), error) && read_texture(device, image.Get(), again, error));
	CHECK(first.values == again.values);
}

// 違う結果になったら、気づけるか
void test_fingerprint(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	Simulation s;
	Fingerprint f;
	const auto add = [&](int frame, int from) {
		CHECK(ok(s.advance(device, small_record(), from, error), error));
		f.add(device, frame, s.state());
	};
	add(1, 20);
	add(2, 21);
	add(1, 20);
	f.collect(device, true);
	CHECK(f.report().compared == 1 && f.report().different == 0);
	add(1, 20);
	add(2, 20);	 // 前と違う状態
	f.collect(device, true);
	CHECK(f.report().compared == 3 && f.report().different == 1 && f.report().first == 2);
	// 煙の1画素が、いちばん小さい刻みだけ違っても気づく
	FluidState copy;
	CHECK(ok(copy.create(device, s.solver().grid(), error), error));
	copy.copy_from(device, s.state());
	const uint16_t tiny[4] = { 1, 0, 0, 0 };
	const D3D11_BOX box{ 3, 5, 0, 4, 6, 1 };
	CHECK(read(device, copy.smoke).at(3, 5) == 0.0f);
	device.context()->UpdateSubresource(copy.smoke.texture.Get(), 0, &box, tiny, 8, 0);
	f.add(device, 1, copy);
	f.collect(device, true);
	CHECK(f.report().compared == 4 && f.report().different == 2);
	// 設定が変わったら、前の結果とは比べない
	f.drop_from(1);
	add(1, 5);
	f.collect(device, true);
	CHECK(f.report().compared == 4);
}

// 待つ時間を過ぎたら途中で止め、続きから進む。着いた絵は、一度に計算したときと同じ
void test_wait(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	const auto record = std::make_shared<const Record>(moving_record());
	Simulation straight, s;
	CHECK(ok(straight.advance(device, record, 40, {}, error), error));
	CHECK(straight.done() && straight.progress().done == 46 && straight.progress().total == 46);  // 始まる前の6も入れる
	const CacheLimits least{ 0, 0.0, 0.0 };	 // いちばん少ない置き場所でも進む
	for (int step = 1; step <= 46; step++) {
		CHECK(ok(s.advance(device, record, 40, least, error, 0.0), error));	 // 0秒なら、1フレームだけ進む
		CHECK(s.progress().done == step && s.done() == (step == 46) && s.computed() == step);
	}
	CHECK(save(device, s) == save(device, straight));
	CHECK(ok(s.advance(device, record, 40, least, error, 0.0), error) && s.done() && s.computed() == 46);
}

// 複数の流体で、VRAMとメモリの全体の量と、待つ時間を分け合う
void test_pool(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	const auto free = device.free();
	std::printf("空き：VRAM %.0f MB、メモリ %.0f MB\n", free.vram / 1e6, free.memory / 1e6);
	CHECK(free.vram >= 0.0 && free.memory > 0.0);

	const auto record = std::make_shared<const Record>(moving_record());
	const double size = state_bytes(*record);
	std::map<int, Saved> right;
	{
		Simulation s;
		for (const int f : { 50, 60, 70 }) {
			CHECK(ok(s.advance(device, record, f, {}, error), error));
			right[f] = save(device, s);
		}
	}
	Pool pool;
	Fluid a(pool), b(pool);
	auto c = std::make_unique<Fluid>(pool);
	int64_t drawing = 0;
	const auto pretend = [&] {	// 全体で VRAM 32、メモリ 22 に見せる（使えるのは約半分）
		double used_vram = 0.0, used_memory = 0.0;
		for (const Fluid* f : { &a, &b, c.get() }) {
			if (!f) continue;
			used_vram += f->simulation.vram_bytes();
			used_memory += f->simulation.memory_bytes();
		}
		device.pretend_free(Device::Free{ size * 32 - used_vram, size * 22 - used_memory });
	};
	const auto draw = [&](std::initializer_list<Fluid*> fluids, int frame, double seconds = Simulation::kNoLimit) {
		drawing++;
		for (Fluid* f : fluids) {
			pretend();
			CHECK(ok(pool.advance(device, *f, { record, frame, { 5, size * 20, size * 10 }, seconds, drawing }, error), error));
			if (f->simulation.done() && right.count(frame)) CHECK(save(device, f->simulation) == right[frame]);
		}
	};
	const auto vram = [](const Fluid& f) { return f.simulation.cached().vram().size(); };
	const auto memory = [](const Fluid& f) { return f.simulation.cached().memory().size(); };
	const auto total = [&] { return vram(a) + vram(b) + (c ? vram(*c) : 0); };
	draw({ &a }, 50);
	CHECK(vram(a) <= 16 && vram(a) >= 13 && memory(a) >= 4 && memory(a) <= 10);
	// 2つになったら半分ずつ。先に多く使っていた物も、次に描くときに減らす
	for (int i = 0; i < 2; i++) draw({ &a, &b }, 60);
	CHECK(total() <= 16 && vram(a) >= 6 && vram(b) >= 6 && memory(a) + memory(b) <= 11);
	// a と b が描かれなくなったら、c のために空ける
	for (int f = 60; f <= 85; f++) draw({ c.get() }, f);
	CHECK(total() <= 16 && vram(*c) >= 13);
	CHECK(vram(a) == 0 && vram(b) == 0 && memory(a) == 0 && memory(b) == 0);
	c.reset();
	draw({ &a, &b }, 60);  // 空にされても、同じ絵

	// 待つ時間は、1回の描画の中で分け合う。時間がなくても1フレームは進む
	a.simulation.clear();
	b.simulation.clear();
	draw({ &a, &b }, 60, 0.0);
	CHECK(a.simulation.progress().done == 1 && b.simulation.progress().done == 1 && !a.simulation.done());
	draw({ &a, &b }, 60);
	CHECK(a.simulation.done() && b.simulation.done());

	// テクスチャを作れないときは、ほかの流体の分を空けてやり直す
	a.simulation.clear();
	draw({ &b }, 60);
	CHECK(vram(b) > 0);
	device.limit_textures(3);  // 状態1つ分だけ。計算には2つ要る
	CHECK(!pool.advance(device, a, { record, 60, {}, Simulation::kNoLimit, ++drawing }, error) && vram(b) == 0);
	device.limit_textures(-1);
	draw({ &a, &b }, 60);
}

// テクスチャを作れなくなっても、残す数を減らして続ける
void test_shortage(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	const Record params = small_record();
	Simulation right;
	CHECK(ok(right.advance(device, params, 50, error), error));
	const Saved expected = save(device, right);
	Simulation s;
	CHECK(ok(s.advance(device, params, 0, error), error));
	const auto run = [&](int textures) {
		device.limit_textures(textures);
		s.clear();
		const bool done = s.advance(device, params, 50, error);
		device.limit_textures(-1);
		return done;
	};
	for (const int textures : { 6, 8, 20 }) {  // 1つの状態に3枚
		CHECK(ok(run(textures), error));
		CHECK(save(device, s) == expected && static_cast<int>(s.cached().vram().size() + s.cached().memory().size()) <= textures / 3);
	}
	// 2つも置けなければ、理由を返す。余裕ができたら元どおり
	CHECK(!run(4) && !error.empty());
	CHECK(ok(s.advance(device, params, 50, error), error));
	CHECK(save(device, s) == expected);
}

// 極端な設定でも、値が壊れず上限の中に収まる
void test_extreme(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	Record strong = small_record();
	strong.setup.cell = 4.0;
	strong.setup.rate = 10;
	strong.setup.substeps = 1;
	auto& p = strong.frames[0];
	p.buoyancy = 10.0;
	p.cooling = 0.0;
	p.source.heat = p.source.smoke = 10.0;
	p.fade = 0.0;
	p.source.size = 200.0;
	Record down = strong;
	down.frames[0].buoyancy = -10.0;
	down.frames[0].source.y = -80.0;
	down.frames[0].source.blur = 0.0;
	down.frames[0].source.size = 1.0;
	Record outside = strong;
	outside.frames[0].source.y = -5000.0;
	for (const auto& params : { strong, down, outside }) {
		Simulation s;
		CHECK(ok(s.advance(device, params, 600, error), error));
		const Saved v = save(device, s);
		const auto inside = [](const std::vector<float>& values, float low, float high) {
			return std::all_of(values.begin(), values.end(), [=](float x) { return x >= low && x <= high; });  // NaN なら false
		};
		CHECK(inside(v.velocity, -20000.0f, 20000.0f));
		CHECK(inside(v.heat, 0.0f, 100.0f));
		CHECK(inside(v.smoke, 0.0f, 100.0f));
		std::printf("極端な設定で600フレーム：流速の最大 %.0f px/秒\n", *std::max_element(v.velocity.begin(), v.velocity.end()));
	}
}

// 長く続けても、画面全体の流れが速くなり続けない（速くなると、煙が1回ごとに離れて玉に見える）
void test_long(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	Record params = small_record();
	params.setup.cell = params.setup.texel = 4.0;
	params.setup.rate = 30;
	Simulation s;
	for (int second = 4; second <= 24; second += 4) {
		CHECK(ok(s.advance(device, params, second * 30, error), error));
		const Pixels v = read(device, s.state().velocity);
		double x = 0.0, y = 0.0;
		for (size_t i = 0; i < v.values.size(); i += 2) {
			x += v.values[i];
			y += v.values[i + 1];
		}
		const double count = static_cast<double>(v.values.size() / 2);
		std::printf("%2d秒後の流速の平均：横 %.0f、縦 %.0f px/秒\n", second, x / count, y / count);
		CHECK(std::hypot(x / count, y / count) < 150.0);
	}
}

// 煙が消える時間、煙の画像の大きさ
void test_smoke(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	const auto total = [&](const Record& params) {
		Simulation s;
		CHECK(ok(s.advance(device, params, 60, error), error));
		const Pixels p = read(device, s.state().smoke);
		double sum = 0.0;
		for (UINT y = 0; y < p.height; y++)
			for (UINT x = 0; x < p.width; x++) sum += p.at(x, y, 0);
		CHECK(std::all_of(p.values.begin(), p.values.end(), [i = 0](float v) mutable { return i++ % 4 == 0 || v == 0.0f; }));  // 発生源1だけ
		return sum * params.setup.texel * params.setup.texel;  // px² あたり
	};
	Record params = small_record();
	const double normal = total(params);
	params.frames[0].fade = 0.0;
	const double forever = total(params);
	params.frames[0].fade = 0.5;
	const double quick = total(params);
	std::printf("60フレーム後の煙の量：消える時間 0.5秒 %.0f、4秒 %.0f、消えない %.0f\n", quick, normal, forever);
	CHECK(quick < normal * 0.8 && normal < forever * 0.95);
	// 煙の画像の大きさを変えても、量はほぼ同じ
	for (const double texel : { 0.5, 2.0 }) {
		params = small_record();
		params.setup.texel = texel;
		CHECK(std::abs(total(params) / normal - 1.0) < 0.1);
	}
}

// 絵と確認表示。直接書ける画像と書けない画像で同じ絵になり、計算の前と後で本体の描画の状態が変わらない
void test_look(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	ComPtr<ID3D11DeviceContext> context;
	d3d->GetImmediateContext(&context);
	const Record params = small_record();
	const UINT w = static_cast<UINT>(params.setup.width), h = static_cast<UINT>(params.setup.height);
	const auto writable = create_image(d3d, w, h, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET | D3D11_BIND_UNORDERED_ACCESS);
	const auto plain = create_image(d3d, w, h, D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET);
	ComPtr<ID3D11RenderTargetView> rtv;
	CHECK(SUCCEEDED(d3d->CreateRenderTargetView(plain.Get(), nullptr, &rtv)));
	const D3D11_VIEWPORT viewport{ 1, 2, 30, 29, 0, 1 };
	context->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
	context->RSSetViewports(1, &viewport);
	context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);

	StateSnapshot before, after;
	before.capture(context.Get());
	{
		const StateScope scope(device);
		Simulation s;
		Look look;
		CHECK(ok(s.advance(device, params, 40, error), error));
		const Saved state = save(device, s);
		for (const View view : { View::Result, View::Velocity, View::Pressure, View::Heat }) {
			Pixels direct, copied;
			CHECK(ok(look.draw(device, s.solver(), s.state(), view, LookParams{}, writable.Get(), error), error));
			CHECK(ok(look.draw(device, s.solver(), s.state(), view, LookParams{}, plain.Get(), error), error));
			CHECK(read_texture(device, writable.Get(), direct, error) && read_texture(device, plain.Get(), copied, error));
			CHECK(direct.values == copied.values);
			CHECK(direct.at(w - 1, h - 1, 3) == (view == View::Result ? 0.0f : 1.0f));	// 煙のない所は透明
			CHECK(*std::max_element(direct.values.begin(), direct.values.end()) <= 1.0f);
			const UINT x = w / 2, y = h / 2 + 60;  // 発生源の少し上。左右から吸い込まれ、中は上へ流れる
			CHECK(direct.at(x, y, 0) + direct.at(x, y, 1) + direct.at(x, y, 2) > 0.1f);
		}
		// 見た目の値：乗算済みアルファで、色と濃さが効く
		LookParams red;
		red.color[1] = red.color[2] = 0.0f;
		Pixels white, colored, thick;
		CHECK(look.draw(device, s.solver(), s.state(), View::Result, LookParams{}, writable.Get(), error) && read_texture(device, writable.Get(), white, error));
		CHECK(look.draw(device, s.solver(), s.state(), View::Result, red, writable.Get(), error) && read_texture(device, writable.Get(), colored, error));
		red.density = 3.0;
		CHECK(look.draw(device, s.solver(), s.state(), View::Result, red, writable.Get(), error) && read_texture(device, writable.Get(), thick, error));
		const UINT x = w / 2, y = h / 2 + 80;  // 発生源の真ん中
		CHECK(std::abs(white.at(x, y, 3) - 0.95f) < 0.01f && white.at(x, y, 0) == white.at(x, y, 3));
		CHECK(colored.at(x, y, 0) == white.at(x, y, 0) && colored.at(x, y, 1) == 0.0f && colored.at(x, y, 3) == white.at(x, y, 3));
		CHECK(thick.at(x, y, 3) > colored.at(x, y, 3));
		CHECK(save(device, s) == state && s.computed() == 40);	// 絵を作っても色を変えても、流れは計算し直さない
	}
	after.capture(context.Get());
	const std::wstring different = before.diff(after);
	if (!different.empty()) std::fprintf(stderr, "違う：%ls\n", different.c_str());
	CHECK(different.empty());
	// 変わったときは気づけるか
	ID3D11RenderTargetView* none = nullptr;
	context->OMSetRenderTargets(1, &none, nullptr);
	after.capture(context.Get());
	CHECK(!before.diff(after).empty());
	context->ClearState();
}

// 別のデバイスになったら、始めから作り直して同じ結果になる
void test_device(ID3D11Device* d3d) {
	const auto other = create_device();
	Device device;
	Simulation s;
	std::wstring error;
	CHECK(!device.attach(nullptr, error) && !error.empty());
	const Record params = small_record();
	Saved first, second;
	CHECK(device.attach(d3d, error));
	const int generation = device.generation();
	{
		const StateScope scope(device);
		CHECK(ok(s.advance(device, params, 5, error), error));
		first = save(device, s);
	}
	CHECK(device.attach(d3d, error) && device.generation() == generation);
	CHECK(device.attach(other.Get(), error) && device.generation() == generation + 1);
	{
		const StateScope scope(device);
		CHECK(ok(s.advance(device, params, 5, error), error));
		second = save(device, s);
	}
	CHECK(first == second && s.computed() == 10);
}

} // namespace

// 名前を渡すと、そのテストだけを動かす
int main(int argc, char** argv) {
	const auto device = create_device();
	if (!device) return 1;
	const struct {
		const char* name;
		void (*run)(ID3D11Device*);
	} tests[] = { { "pressure", test_pressure }, { "plume", test_plume }, { "order", test_order },
				  { "cache", test_cache },		 { "change", test_change },		{ "fingerprint", test_fingerprint }, { "wait", test_wait }, { "pool", test_pool }, { "shortage", test_shortage },
				  { "extreme", test_extreme }, { "long", test_long },	 { "smoke", test_smoke }, { "look", test_look },   { "device", test_device } };
	for (const auto& t : tests)
		if (argc < 2 || std::any_of(argv + 1, argv + argc, [&](const char* a) { return std::strcmp(a, t.name) == 0; })) t.run(device.Get());
	std::printf("%d ok, %d failed\n", g_passed, g_failed);
	return g_failed == 0 ? 0 : 1;
}

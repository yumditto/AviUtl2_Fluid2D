// 計算シェーダーのテスト。GPUのない所でも動くように、ソフトウェアのデバイス（WARP）を使う
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <vector>

#include "gpu_test_tools.h"
#include "sim/look.h"
#include "sim/pool.h"
#include "sim/state_check.h"

namespace {

ComPtr<ID3D11Device> create_device() {
	ComPtr<ID3D11Device> device;
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
	const HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &device, nullptr, nullptr);
	if (FAILED(hr)) std::fprintf(stderr, "%ls\n", hr_text(L"D3D11CreateDevice", hr).c_str());
	return device;
}

// 計算し直したフレームが、どれも前と同じだったか（プラグインが実機で出す数と同じ物）
bool all_same(Device& device, Simulation& s, long long least) {
	s.fingerprint().collect(device, true);
	const auto& r = s.fingerprint().report();
	if (r.compared < least || r.different) std::fprintf(stderr, "比べた数 %lld、違った数 %lld\n", r.compared, r.different);
	return r.compared >= least && r.different == 0;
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
		Borders borders;
	} screens[] = { { 1920, 1080, 2.0, {} }, { 512, 512, 1.0, {} }, { 1080, 1920, 4.0, {} }, { 1500, 100, 2.0, {} }, { 37, 20, 1.0, {} },
					{ 1920, 1080, 2.0, kWalls }, { 1920, 1080, 4.0, kLoops }, { 1920, 1080, 4.0, kFloor }, { 1920, 1080, 4.0, kTunnel }, { 1080, 1920, 4.0, kCup }, { 40, 20, 2.0, kWalls }, { 1500, 100, 4.0, kLoops } };
	for (const auto& s : screens) {
		const Grid g = make_grid(s.width, s.height, s.cell, 1.0, s.borders);
		const Borders& b = g.borders;
		const bool closed = b.left != Border::Open && b.top != Border::Open && b.right != Border::Open && b.bottom != Border::Open;
		const double share_x = g.cell * g.cell / (g.cell_x * g.cell_x), share_y = g.cell * g.cell / (g.cell_y * g.cell_y);
		Multigrid m;
		CHECK(ok(m.prepare(device, g, error), error));
		// 細かいでたらめと、大きな山と谷を混ぜた右辺
		std::mt19937 random(1);
		std::uniform_real_distribution<float> noise(-1.0f, 1.0f);
		std::vector<float> right(static_cast<size_t>(g.nx) * static_cast<size_t>(g.ny));
		for (int y = 0; y < g.ny; y++)
			for (int x = 0; x < g.nx; x++)
				right[static_cast<size_t>(y * g.nx + x)] = noise(random) + 2.0f * std::sin(6.0f * static_cast<float>(x) / static_cast<float>(g.nx)) * std::cos(5.0f * static_cast<float>(y) / static_cast<float>(g.ny));
		if (closed) {  // 出ていく所がないので、合計が0でないと答えがない
			double sum = 0.0;
			for (const float v : right) sum += v;
			for (float& v : right) v -= static_cast<float>(sum / static_cast<double>(right.size()));
		}
		device.context()->UpdateSubresource(m.right().texture.Get(), 0, nullptr, right.data(), static_cast<UINT>(g.nx) * 4, 0);
		double left_over[3] = {};
		for (int cycles = 1; cycles <= 3; cycles++) {
			m.solve(device, cycles);
			const Pixels p = read(device, m.pressure());
			std::vector<double> residual, source;
			for (int y = 0; y < g.ny; y++) {
				for (int x = 0; x < g.nx; x++) {
					const double here = p.at(static_cast<UINT>(x), static_cast<UINT>(y));
					// 流れ出る端の外は、内側の逆の値。壁の外は、内側と同じ値。つながる端の外は、反対側
					const auto side = [&](int dx, int dy) {
						int i = x + dx, j = y + dy;
						const Border border = i < 0 ? b.left : i >= g.nx ? b.right : j < 0 ? b.top : j >= g.ny ? b.bottom : Border::Loop;
						if (border != Border::Loop) return border == Border::Open ? -here : here;
						i = (i + g.nx) % g.nx;
						j = (j + g.ny) % g.ny;
						return static_cast<double>(p.at(static_cast<UINT>(i), static_cast<UINT>(j)));
					};
					const double f = right[static_cast<size_t>(y * g.nx + x)];
					residual.push_back(share_x * (side(-1, 0) + side(1, 0) - 2.0 * here) + share_y * (side(0, -1) + side(0, 1) - 2.0 * here) - f);
					source.push_back(f);
				}
			}
			left_over[cycles - 1] = rms(residual) / rms(source);
		}
		std::printf("圧力の残り：端 %d%d%d%d、升目 %dx%d（%d 段）Vサイクル1回 %.3f%%、2回 %.3f%%、3回 %.4f%%\n", static_cast<int>(b.left), static_cast<int>(b.top), static_cast<int>(b.right), static_cast<int>(b.bottom), g.nx, g.ny, g.levels, left_over[0] * 100.0, left_over[1] * 100.0,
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
	Record params = small_record();
	params.frames[0].sources[0].noise = 0.0f;  // 左右で同じになるように
	calm(params);
	CHECK(ok(s.advance(device, params, 25, error), error));  // もっと進めると、わずかな差から自然に左右へ揺れ始める（35フレームほどから）
	CHECK(s.computed() == 25);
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
	const double source_y = g.top + (params.setup.height * 0.5 + params.at(25).sources[0].y) / g.cell;
	std::printf("熱の真ん中は、発生源より %.0f px 上。左右の差の最大 %.4f\n", (source_y - height / sum) * g.cell, difference);
	CHECK(sum > 0.0 && height / sum < source_y - 10.0);
	CHECK(difference < 0.05);
}

// 発生源4つを全部使い、動かして、端も混ぜた設定
Record busy_record() {
	Record r = small_record();
	r.setup.preroll = 0.1;
	r.setup.borders = kTunnel;
	auto& s = r.frames[0].sources;
	s[0].size = 20.0f;
	s[0].speed = 300.0f;
	s[1].kind = SourceKind::Line;
	s[1].timing = Timing::Interval;
	s[1].interval = 0.2f;
	s[1].x = -140.0f, s[1].y = 60.0f, s[1].x2 = -60.0f, s[1].y2 = 90.0f, s[1].size = 6.0f;
	s[2].kind = SourceKind::Ring;
	s[2].x = 90.0f, s[2].y = 0.0f, s[2].size = 60.0f, s[2].blur = 8.0f, s[2].radial = 200.0f;
	s[3].kind = SourceKind::Box;
	s[3].timing = Timing::Once;
	s[3].x = 0.0f, s[3].y = -60.0f, s[3].width = 80.0f, s[3].height = 16.0f, s[3].start = 0.1f;
	r.frames.resize(40, r.frames[0]);
	for (size_t i = 0; i < r.frames.size(); i++) {
		const float t = static_cast<float>(i);
		auto& f = r.frames[i].sources;
		f[0].x = t * 12.0f - 150.0f;  // 途中で右の端を越えて、左から出る
		f[1].y2 = 90.0f - t * 2.0f;
		f[3].angle = t * 7.0f;
		f[2].x = i < 20 ? 90.0f : -90.0f;  // 飛び移る
	}
	r.link_motion();
	return r;
}

} // namespace

// 同じフレームは、どの順番で計算しても1ビットも違わない
void check_order(ID3D11Device* d3d, const Record& params) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	check_order(device, params, nullptr);
}
void check_order(Device& device, const Record& params, Pictures* pictures) {
	std::wstring error;
	const auto advance = [&](Simulation& s, const Record& r, int frame) { return ok(s.advance(device, std::make_shared<Record>(r), frame, {}, error, Simulation::kNoLimit, pictures) && s.done(), error); };
	constexpr int kFrames = 24;
	const int all = kFrames + make_stepping(params.setup).preroll;	// 始まる前の分も
	std::vector<Saved> forward;
	Simulation a;
	for (int f = 0; f <= kFrames; f++) {
		CHECK(advance(a, params, f));
		forward.push_back(save(device, a));
	}
	CHECK(a.computed() == all);
	CHECK(forward[5] != forward[6]);
	Simulation b;
	bool same = true;
	for (const int f : { 24, 23, 11, 10, 9, 0, 17, 17, 3, 24 }) {
		CHECK(advance(b, params, f));
		same = same && save(device, b) == forward[static_cast<size_t>(f)];
	}
	CHECK(same && b.computed() == all);	 // 残っている状態は、計算し直さない
	// 設定を変えて戻しても同じ
	Record other = params;
	other.frames[0].buoyancy = 3.0;
	if (other.setup.sheet()) other.frames[1].sheet.melt += 0.5f;  // 「流体化」の最初のフレームは、絵がまだ動いていない
	CHECK(advance(b, other, 24));
	CHECK(save(device, b) != forward[24]);
	CHECK(advance(b, params, 24));
	CHECK(save(device, b) == forward[24]);
}

namespace {

void test_order(ID3D11Device* d3d) {
	Record params = small_record();
	params.setup.preroll = 0.1;
	check_order(d3d, params);
}
void test_order_busy(ID3D11Device* d3d) { check_order(d3d, busy_record()); }

// 発生源が動く、100フレームの設定。30fps なので1フレームを2回に分ける。画面は、たくさん計算できるように小さくする
Record moving_record() {
	Record r;
	r.setup.width = 160;
	r.setup.height = 120;
	r.setup.rate = 30;
	r.setup.preroll = 0.2;
	r.frames[0].sources[0].y = 40.0;
	r.frames[0].sources[0].size = 20.0;
	r.frames.resize(100, r.frames[0]);
	for (int i = 0; i < 100; i++) r.frames[static_cast<size_t>(i)].sources[0].x = i - 50.0;
	return r;
}
double state_bytes(const Record& r) { return static_cast<double>(FluidState::bytes(make_grid(r.setup))); }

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
	for (int i = 63; i < 100; i++) later.frames[static_cast<size_t>(i)].sources[0].heat = 4.0;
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
	// 初めに違ったフレームだけを、どこの何が違ったかと一緒に受け取る（2 は、1 が合っていたので入る）
	const auto found = f.take_differences();
	CHECK(found.size() == 2 && f.take_differences().empty());
	if (found.size() == 2) {
		const auto& d = found[1];
		CHECK(found[0].frame == 2 && found[0].before == 2 && found[0].now == 5);
		CHECK(d.frame == 1 && d.places[Fingerprint::kSmoke] == 1 && d.places[Fingerprint::kVelocity] == 0 && d.places[Fingerprint::kHeat] == 0 && d.x == 0 && d.y == 0 && !d.values);
	}
	f.add(device, 2, copy);	 // 前のフレームから違うので、数えるだけ
	f.collect(device, true);
	CHECK(f.report().different == 3 && f.take_differences().empty());
	// 設定が変わったら、前の結果とは比べない
	f.drop_from(1);
	add(1, 5);
	f.collect(device, true);
	CHECK(f.report().compared == 5);
	// 控えの煙の1画素を変えると、次のフレームから結果が変わる。見つけてすぐ、もう一度計算して見比べる（今の計算どうしは同じ）
	Simulation broken;
	const auto record = std::make_shared<const Record>(small_record());
	const CacheLimits few{ 0, 0.0, 1e9 }, many;	 // few は、VRAMに2フレームだけ残す
	CHECK(ok(broken.advance(device, record, 40, few, error), error) && broken.cached().memory().count(30) == 1);
	if (broken.cached().memory().count(30) == 0) return;
	const uint16_t thick[4] = { 0x3c00, 0, 0, 0 };
	copy.copy_from(device, broken.cached().memory().at(30));
	device.context()->UpdateSubresource(copy.smoke.texture.Get(), 0, &box, thick, 8, 0);
	broken.cached().memory().at(30).copy_from(device, copy);
	CHECK(ok(broken.advance(device, record, 31, many, error), error));
	broken.fingerprint().collect(device, true);
	CHECK(ok(broken.advance(device, record, 32, many, error), error));
	const auto wrong = broken.fingerprint().take_differences();
	CHECK(wrong.size() == 1 && wrong[0].frame == 31 && wrong[0].texels == 0);
	if (wrong.size() == 1) CHECK(wrong[0].amount > 0.5 && wrong[0].amount < 1.5 && broken.fingerprint().report().most >= wrong[0].amount);  // 変えた1画素の量は1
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
void check_extreme(ID3D11Device* d3d, bool closed) {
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
	p.sources[0].heat = p.sources[0].smoke = 10.0;
	p.fade = 0.0;
	p.sources[0].size = 200.0;
	Record down = strong;
	down.frames[0].buoyancy = -10.0;
	down.frames[0].sources[0].y = -80.0;
	down.frames[0].sources[0].blur = 0.0;
	down.frames[0].sources[0].size = 1.0;
	Record outside = strong;
	outside.frames[0].sources[0].y = -5000.0;
	// 発生源4つと、閉じた画面
	Record busy = busy_record();
	busy.setup.cell = 4.0;
	busy.setup.rate = 10;
	busy.setup.substeps = 1;
	for (auto& f : busy.frames) {
		f.buoyancy = 10.0;
		f.fade = f.cooling = 0.0;
		for (auto& source : f.sources) {
			source.timing = Timing::Always;
			source.speed = 5000.0f;
			source.radial = 5000.0f;
			source.inherit = 10.0f;
			source.smoke = source.heat = 10.0f;
		}
	}
	Record boxed = busy, looped = busy, sucked = strong, corner = strong;
	boxed.setup.borders = kWalls;
	looped.setup.borders = kLoops;
	sucked.frames[0].sources[0].kind = SourceKind::Edge;
	sucked.frames[0].sources[0].radial = -5000.0f;
	corner.setup.borders = kWalls;
	corner.frames[0].sources[0].x = 160.0f;
	corner.frames[0].sources[0].y = 120.0f;
	corner.frames[0].sources[0].size = 0.0f;
	corner.frames[0].sources[0].speed = 5000.0f;
	corner.frames[0].sources[0].direction = 45.0f;
	constexpr int kFrames = 600;
	for (const auto& params : closed ? std::vector{ boxed, looped, corner, sucked } : std::vector{ strong, down, outside, busy }) {
		Simulation s;
		CHECK(ok(s.advance(device, params, kFrames, error), error));
		const Saved v = save(device, s);
		const auto inside = [](const std::vector<float>& values, float low, float high) {
			return std::all_of(values.begin(), values.end(), [=](float x) { return x >= low && x <= high; });  // NaN なら false
		};
		CHECK(inside(v.velocity, -20000.0f, 20000.0f));
		CHECK(inside(v.heat, 0.0f, 100.0f));
		CHECK(inside(v.smoke, 0.0f, 100.0f));
		std::printf("極端な設定で%dフレーム：流速の最大 %.0f px/秒\n", kFrames, *std::max_element(v.velocity.begin(), v.velocity.end()));
	}
}
void test_extreme(ID3D11Device* d3d) { check_extreme(d3d, false); }
void test_extreme_closed(ID3D11Device* d3d) { check_extreme(d3d, true); }

// 長く続けても、画面全体の流れが速くなり続けない（速くなると、煙が1回ごとに離れて玉に見える）
void check_long(ID3D11Device* d3d, const Borders& borders) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	Record params = small_record();
	params.setup.cell = params.setup.texel = 4.0;
	params.setup.rate = 30;
	params.setup.borders = borders;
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
		CHECK(std::hypot(x / count, y / count) < 190.0);  // 上がる力100%を1.6倍にしたとき（v0.4.0）、流れの速さに合わせて√1.6倍に広げた。1分続けても、増え続けない
	}
}
void test_long(ID3D11Device* d3d) { check_long(d3d, {}); }
void test_long_closed(ID3D11Device* d3d) { check_long(d3d, kWalls); }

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
	Record params = small_record();
	params.frames[0].sources[0].noise = 0.0f;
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
		for (const View view : { View::Result, View::Velocity, View::Pressure, View::Heat, View::Source }) {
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
		LookParams plain_look;	// 影も立体感もない、発生源の色のままの絵
		plain_look.shadow = plain_look.relief = 0.0;
		LookParams red = plain_look;
		red.colors[0].g = red.colors[0].b = 0.0f;
		Pixels white, colored, thick;
		CHECK(look.draw(device, s.solver(), s.state(), View::Result, plain_look, writable.Get(), error) && read_texture(device, writable.Get(), white, error));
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

// 止まった流れに1回だけ出した煙が、形の式どおりか（縁が階段にならない）。式と同じ値を、テストの側でも計算する
void test_shapes(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	const auto smoothstep = [](double from, double to, double x) {
		const double t = std::clamp((x - from) / (to - from), 0.0, 1.0);
		return t * t * (3.0 - 2.0 * t);
	};
	constexpr double kBlur = 6.0;
	const auto solid = [&](double away) { return 1.0 - smoothstep(-kBlur / 2, kBlur / 2, away); };
	const struct {
		const char* name;
		SourceKind kind;
		std::function<double(double, double)> right;  // 画面の真ん中からの位置 → 煙の量
	} shapes[] = {
		{ "点", SourceKind::Point, [&](double x, double y) { return solid(std::hypot(x - 10.3, y + 20.6) - 25.0); } },
		{ "線", SourceKind::Line, [&](double x, double y) {
			 const double dx = 80.0 - 10.3, dy = 41.0 + 20.6, t = std::clamp(((x - 10.3) * dx + (y + 20.6) * dy) / (dx * dx + dy * dy), 0.0, 1.0);
			 return solid(std::hypot(x - 10.3 - dx * t, y + 20.6 - dy * t) - 25.0);
		 } },
		{ "円", SourceKind::Ring, [&](double x, double y) { return 1.0 - smoothstep(0.0, kBlur / 2, std::abs(std::hypot(x - 10.3, y + 20.6) - 25.0)); } },
		{ "四角", SourceKind::Box, [&](double x, double y) {
			 const double c = std::cos(0.5), s = std::sin(0.5), px = x - 10.3, py = y + 20.6;
			 const double qx = std::abs(px * c + py * s) - 45.0, qy = std::abs(py * c - px * s) - 15.0;
			 return solid(std::hypot(std::max(qx, 0.0), std::max(qy, 0.0)) + std::min(std::max(qx, qy), 0.0));
		 } },
		{ "画面の辺", SourceKind::Edge, [&](double, double y) { return 1.0 - smoothstep(0.0, kBlur, 120.0 - y); } },
	};
	for (const auto& shape : shapes) {
		Record r = small_record();
		auto& s = r.frames[0].sources[0];
		s.kind = shape.kind;
		s.x = 10.3f, s.y = -20.6f, s.x2 = 80.0f, s.y2 = 41.0f, s.size = 50.0f, s.width = 90.0f, s.height = 30.0f;
		s.angle = static_cast<float>(0.5 * 180.0 / 3.14159265358979);
		s.blur = static_cast<float>(kBlur);
		s.heat = s.speed = s.noise = 0.0f;
		Simulation simulation;
		CHECK(ok(simulation.advance(device, r, 1, error), error));
		const Pixels p = read(device, simulation.state().smoke);
		const Grid& g = simulation.solver().grid();
		double most = 0.0, sum = 0.0;
		for (UINT y = 0; y < p.height; y++) {
			for (UINT x = 0; x < p.width; x++) {
				const double here = p.at(x, y), right = shape.right((x + 0.5) * g.texel_x - g.left * g.cell_x - 160.0, (y + 0.5) * g.texel_y - g.top * g.cell_y - 120.0);
				most = std::max(most, std::abs(here - right));
				sum += here;
			}
		}
		std::printf("%s：式との差の最大 %.4f、煙の量 %.0f\n", shape.name, most, sum);
		CHECK(most < 0.02 && sum > 100.0);
	}
}

double smoke_total(const Pixels& p, uint32_t channel = 0) {
	double sum = 0.0;
	for (UINT y = 0; y < p.height; y++)
		for (UINT x = 0; x < p.width; x++) sum += p.at(x, y, channel);
	return sum;
}

// 出す時間、放射、発生源の動き
void test_emission(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	const auto smoke_after = [&](const Record& r, int frame) {
		Simulation s;
		CHECK(ok(s.advance(device, r, frame, error), error));
		return read(device, s.state().smoke);
	};
	const Grid g = make_grid(small_record().setup);
	// 画面の真ん中からの位置の画素
	const auto at = [&](const Pixels& p, double x, double y) {
		return p.at(static_cast<UINT>(std::lround(g.left * g.cell_x + 160.0 + x)), static_cast<UINT>(std::lround(g.top * g.cell_y + 120.0 + y)));
	};
	Record still = small_record();	// 流れを起こさない発生源
	still.frames[0].fade = 0.0;
	auto& base = still.frames[0].sources[0];
	base.heat = base.speed = base.noise = 0.0f;
	base.size = 24.0f;
	base.blur = 6.0f;
	base.y = 0.0f;

	// 最初だけ：出し終わったら、増えない
	Record once = still;
	once.frames[0].sources[0].timing = Timing::Once;
	once.frames[0].sources[0].start = 0.2f;
	CHECK(smoke_total(smoke_after(once, 11)) == 0.0 && smoke_total(smoke_after(once, 13)) > 100.0);
	once.frames[0].sources[0].speed = 200.0f;
	const double end = smoke_total(smoke_after(once, 19)), later = smoke_total(smoke_after(once, 40));
	std::printf("最初だけ：出し終わった煙の量 %.0f、その21フレーム後 %.0f\n", end, later);
	CHECK(std::abs(later / end - 1.0) < 0.1);

	// 動く発生源：1フレームに自分の大きさより大きく動いても、跡がつながる。飛び移ったときは、途中に出さない
	Record moving = still;
	moving.frames.resize(8, moving.frames[0]);
	for (size_t i = 0; i < 8; i++) moving.frames[i].sources[0].x = std::min(static_cast<float>(i), 5.0f) * 50.0f - 125.0f;
	moving.link_motion();
	Record jump = still;
	jump.frames.resize(8, jump.frames[0]);
	for (size_t i = 0; i < 8; i++) jump.frames[i].sources[0].x = i < 4 ? -125.0f : 125.0f;
	jump.link_motion();
	Record alone = moving;	// 動きを流れに伝えない
	for (auto& f : alone.frames) f.sources[0].inherit = 0.0f;
	const Pixels trail = smoke_after(alone, 7), jumped = smoke_after(jump, 7), carried = smoke_after(moving, 7);
	double least = 1.0;
	for (int x = -125; x <= 125; x++) least = std::min(least, static_cast<double>(at(trail, x, 0.0)));
	std::printf("動いた跡の、いちばん薄い所 %.3f\n", least);
	CHECK(least > 0.98 && at(jumped, -125.0, 0.0) > 0.98f && at(jumped, 125.0, 0.0) > 0.98f);
	bool empty = true;
	for (int x = -105; x <= 105; x++) empty = empty && at(jumped, x, 0.0) == 0.0f;
	CHECK(empty && carried.values != trail.values);
	// 「動きを伝える」なら、止まったあとも前へ流れていく
	const auto front = [&](const Pixels& p) {
		int x = 159;
		while (x > 0 && at(p, x, 0.0) < 0.3f) x--;
		return x;
	};
	CHECK(front(carried) > front(trail) + 5);

	// 放射：四方へ吹き出す。マイナスなら吸い込む
	for (const float radial : { 300.0f, -300.0f }) {
		Record r = still;
		r.frames[0].sources[0].radial = radial;
		Simulation s;
		CHECK(ok(s.advance(device, r, 10, error), error));
		const Pixels v = read(device, s.solver().flow());
		const double x = g.left + 160.0 / g.cell, y = g.top + 120.0 / g.cell;
		const auto speed = [&](double dx, double dy, uint32_t axis) { return v.at(static_cast<UINT>(x + dx / g.cell), static_cast<UINT>(y + dy / g.cell), axis) / static_cast<double>(radial); };
		std::printf("放射 %.0f：縁の速さは、その %.2f・%.2f・%.2f・%.2f 倍\n", radial, -speed(-13, 0, 0), speed(13, 0, 0), -speed(0, -13, 1), speed(0, 13, 1));
		for (const double k : { -speed(-13, 0, 0), speed(13, 0, 0), -speed(0, -13, 1), speed(0, 13, 1) }) CHECK(k > 0.6 && k < 1.3);
	}
}

// 別のレイヤーの絵を出す発生源
Record layer_record(uint64_t picture) {
	Record r = small_record();
	auto& s = r.frames[0].sources[0];
	s.kind = SourceKind::Layer;
	s.picture = picture;
	s.body = 1;
	s.x = 10.3f, s.y = -20.6f, s.width = s.height = 1.0f;
	s.heat = s.speed = s.noise = s.blur = 0.0f;
	return r;
}

// 絵の形・位置・拡大率・角度・色
void test_layers(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	Pictures pictures;
	// 4つに分けて、左上から 1、3/4、1/2、1/4
	const auto level = [](double x, double y) { return 1.0 - (x > 0.5 ? 0.25 : 0.0) - (y > 0.5 ? 0.5 : 0.0); };
	const auto image = paint(device, 60, 40, [&](double x, double y) {
		const float a = static_cast<float>(level(x, y));
		return std::array<float, 4>{ a, a * 0.5f, 0.0f, a };
	});
	for (const Channel c : { Channel::Alpha, Channel::Luma, Channel::Color }) CHECK(ok(pictures.add(device, 1 + static_cast<uint64_t>(c), image.Get(), c, 1.0, -1, error), error));
	const struct {
		const char* name;
		float scale_x, scale_y, angle, blur;
		Channel channel;
	} cases[] = { { "等倍", 1.0f, 1.0f, 0.0f, 0.0f, Channel::Alpha }, { "拡大と回転", 2.5f, 1.8f, 30.0f, 0.0f, Channel::Alpha }, { "裏返しと縮小", -1.0f, 0.7f, -100.0f, 0.0f, Channel::Alpha },
				  { "ぼかし", 2.0f, 2.0f, 30.0f, 10.0f, Channel::Alpha },  { "輝度", 2.0f, 2.0f, 0.0f, 0.0f, Channel::Luma },	   { "色", 2.0f, 2.0f, 30.0f, 0.0f, Channel::Color } };
	for (const auto& c : cases) {
		Record r = layer_record(1 + static_cast<uint64_t>(c.channel));
		r.setup.tint = c.channel == Channel::Color;
		auto& s = r.frames[0].sources[0];
		s.channel = c.channel;
		s.width = c.scale_x, s.height = c.scale_y, s.angle = c.angle, s.blur = c.blur;
		Simulation simulation;
		CHECK(ok(simulation.advance(device, std::make_shared<Record>(r), 1, {}, error, Simulation::kNoLimit, &pictures), error) && simulation.done());
		const Pixels p = read(device, simulation.state().smoke);
		Pixels tint;
		if (r.setup.tint) tint = read(device, simulation.state().tint);
		const Grid& g = simulation.solver().grid();
		const double turn = c.angle * 3.14159265358979 / 180.0, half_x = 30.0 * std::abs(c.scale_x), half_y = 20.0 * std::abs(c.scale_y), clear = c.blur + 1.5;	 // 境目に近い所は比べない
		const double strength = c.channel == Channel::Luma ? 0.299 + 0.587 * 0.5 : 1.0;
		double most = 0.0, most_tint = 0.0, sum = 0.0;
		int compared = 0;
		for (UINT y = 0; y < p.height; y++) {
			for (UINT x = 0; x < p.width; x++) {
				const double px = (x + 0.5) * g.texel_x - g.left * g.cell_x - 160.0 - 10.3, py = (y + 0.5) * g.texel_y - g.top * g.cell_y - 120.0 + 20.6;
				const double qx = px * std::cos(turn) + py * std::sin(turn), qy = py * std::cos(turn) - px * std::sin(turn);
				const double away = std::max(std::abs(qx) - half_x, std::abs(qy) - half_y);
				sum += p.at(x, y);
				if (std::abs(away) < clear || (away < 0.0 && std::min(std::abs(qx), std::abs(qy)) < clear)) continue;
				const double right = away > 0.0 ? 0.0 : level(qx * (c.scale_x > 0.0f ? 1.0 : -1.0) > 0.0 ? 1.0 : 0.0, qy > 0.0 ? 1.0 : 0.0) * strength;
				most = std::max(most, std::abs(p.at(x, y) - right));
				compared++;
				if (r.setup.tint) most_tint = std::max({ most_tint, std::abs(tint.at(x, y, 0) - right), std::abs(tint.at(x, y, 1) - right * 0.5), std::abs(static_cast<double>(tint.at(x, y, 2))) });
			}
		}
		const double total = half_x * half_y * 4.0 * 0.625 * strength;
		std::printf("絵（%s）：形との差の最大 %.4f（色は %.4f、%d 画素）、煙の量 %.0f（絵の面積から %.0f）\n", c.name, most, most_tint, compared, sum, total);
		CHECK(most < 0.01 && most_tint < 0.01 && compared > 1000 && std::abs(sum / total - 1.0) < 0.03);
	}
}

// 動く絵：足りなければ手前で止まり、用意すれば続きから進む。どの順でも同じ結果になる
void test_pictures(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	constexpr int kLast = 30;
	const auto image = [&](int frame, float bright = 1.0f) {
		return paint(device, 50, 50, [&](double x, double y) {
			const float a = std::hypot(x - 0.5, y - 0.5) < 0.1 + 0.012 * frame ? 1.0f : 0.0f;
			return std::array<float, 4>{ a * bright, a * static_cast<float>(x), a * static_cast<float>(frame) / kLast, a };
		});
	};
	const auto id_of = [](int frame) { return static_cast<uint64_t>(100 + frame); };
	Record r = layer_record(0);
	r.setup.tint = true;
	auto& first = r.frames[0].sources[0];
	first.channel = Channel::Color;
	first.heat = 1.0f, first.speed = 100.0f, first.noise = 0.5f, first.blur = 5.0f;
	r.frames.resize(kLast + 1, r.frames[0]);
	for (int i = 0; i <= kLast; i++) {
		auto& s = r.frames[static_cast<size_t>(i)].sources[0];
		s.picture = id_of(i);
		s.x = static_cast<float>(i) * 3.0f - 60.0f;
		s.angle = static_cast<float>(i) * 2.0f;
	}
	r.link_motion();
	const auto record = std::make_shared<const Record>(r);
	const auto save_all = [&](const Simulation& s) {
		auto v = save(device, s);
		const auto tint = read(device, s.state().tint).values;
		v.smoke.insert(v.smoke.end(), tint.begin(), tint.end());
		return v;
	};
	Pictures all;
	for (int i = 0; i <= kLast; i++) CHECK(ok(all.add(device, id_of(i), image(i).Get(), Channel::Color, 1.0, i, error), error));
	Simulation straight;
	CHECK(ok(straight.advance(device, record, kLast, {}, error, Simulation::kNoLimit, &all), error) && straight.done() && !straight.lacks());
	const Saved right = save_all(straight);

	// 1枚ずつ足す
	Pictures some;
	Simulation s;
	int lacked = 0;
	for (; lacked <= kLast; lacked++) {
		CHECK(ok(s.advance(device, record, kLast, {}, error, Simulation::kNoLimit, &some), error));
		if (!s.lacks()) break;
		CHECK(*s.lacks() == lacked + 1 && !s.done());
		CHECK(ok(some.add(device, id_of(*s.lacks()), image(*s.lacks()).Get(), Channel::Color, 1.0, *s.lacks(), error), error));
	}
	CHECK(lacked == kLast && s.computed() == kLast && save_all(s) == right);
	// 状態を捨てて、途中・戻り・終わりの順に
	const CacheLimits few{ 7, 0.0, 1e9 };
	for (const int frame : { 12, 4, kLast }) CHECK(ok(s.advance(device, record, frame, few, error, Simulation::kNoLimit, &all), error) && s.done());
	CHECK(save_all(s) == right && all_same(device, s, 1));
	// 物が替わったのに絵がなければ、足りないとみなす
	Record none = r;
	for (auto& f : none.frames) f.sources[0].picture = 0;
	CHECK(ok(s.advance(device, std::make_shared<Record>(none), 5, {}, error, Simulation::kNoLimit, &all), error) && s.lacks() == 1);
	for (auto& f : none.frames) f.sources[0].body = 0;	// 物がないなら、何も出さないだけ
	CHECK(ok(s.advance(device, std::make_shared<Record>(none), 5, {}, error, Simulation::kNoLimit, &all), error) && s.done() && smoke_total(read(device, s.state().smoke)) == 0.0);

	// 見比べる
	all.compare(device, id_of(9), image(9).Get());
	all.compare(device, id_of(9), image(9, 0.9f).Get());
	all.compare(device, id_of(9), image(10).Get());
	const auto answers = all.collect(device, true);
	CHECK(answers.size() == 3 && answers[0].same && !answers[1].same && !answers[2].same && answers[0].id == id_of(9));
	// 上限を超えたら、drop_first の小さい順に捨てる。使ったばかりの物は残す
	const double one = all.bytes() / static_cast<double>(all.count());
	all.set_limit(one * 20.5);
	for (int i = 20; i <= kLast; i++) CHECK(all.keep(id_of(i)));
	CHECK(all.keep(id_of(0)) && !all.keep(999));
	CHECK(ok(all.add(device, 999, image(3).Get(), Channel::Color, 1.0, -1, error), error));
	CHECK(all.count() == 20 && all.has(999) && all.has(id_of(0)) && !all.has(id_of(1)) && all.has(id_of(kLast)));
	all.set_limit(0.0);
	CHECK(ok(all.add(device, 998, image(3).Get(), Channel::Color, 1.0, -1, error), error) && all.has(998) && all.count() == static_cast<size_t>(Pictures::kKeep));
}

// 画面の端：壁からは漏れず、つながる端では反対側から出る
void test_borders(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	Record jet = small_record();  // 右の端へ吹き付ける。出すのは最初の0.2秒だけ
	jet.frames[0].fade = 0.0;
	jet.frames[0].buoyancy = 0.0;
	auto& s = jet.frames[0].sources[0];
	s.timing = Timing::Once;
	s.length = 0.2f;
	s.x = 100.0f, s.y = 0.0f, s.speed = 900.0f, s.direction = 10.0f, s.noise = 0.0f;
	const struct {
		const char* name;
		Borders borders;
		double least, most;	 // 60フレーム後に残る煙の、出し終わったときに対する割合
	} cases[] = { { "流れ出る", {}, 0.0, 0.6 }, { "壁", kWalls, 0.9, 1.1 }, { "つながる", kLoops, 0.9, 1.1 }, { "左右がつながり、上が壁", kTunnel, 0.9, 1.1 }, { "上だけ開いている", kCup, 0.5, 1.1 } };
	for (const auto& c : cases) {
		Record r = jet;
		r.setup.borders = c.borders;
		Simulation simulation;
		CHECK(ok(simulation.advance(device, r, 12, error), error));
		const double before = smoke_total(read(device, simulation.state().smoke));
		CHECK(ok(simulation.advance(device, r, 60, error), error));
		const Pixels smoke = read(device, simulation.state().smoke), v = read(device, simulation.state().velocity), flow = read(device, simulation.solver().flow());
		const Pixels forced = read(device, simulation.solver().forced(device, simulation.state()));
		const Grid& g = simulation.solver().grid();
		const Borders& b = g.borders;
		const double left = smoke_total(smoke) / before;
		std::printf("端が「%s」：48フレーム後の煙の量 %.2f 倍\n", c.name, left);
		CHECK(left >= c.least && left <= c.most);
		// 壁の上の辺を横切る流れは、ちょうど0。つながる端の両側は、同じ値
		bool stopped = true, joined = true;
		const UINT nx = static_cast<UINT>(g.nx), ny = static_cast<UINT>(g.ny);
		for (const Pixels* p : { &v, &flow, &forced }) {
			for (UINT y = 0; y < ny; y++) {
				stopped = stopped && (b.left != Border::Wall || p->at(0, y, 0) == 0.0f) && (b.right != Border::Wall || p->at(nx, y, 0) == 0.0f);
				joined = joined && (b.left != Border::Loop || p->at(0, y, 0) == p->at(nx, y, 0));
			}
			for (UINT x = 0; x < nx; x++) {
				stopped = stopped && (b.top != Border::Wall || p->at(x, 0, 1) == 0.0f) && (b.bottom != Border::Wall || p->at(x, ny, 1) == 0.0f);
				joined = joined && (b.top != Border::Loop || p->at(x, 0, 1) == p->at(x, ny, 1));
			}
		}
		CHECK(stopped && joined);
	}

	// つながる画面では、発生源を横へ半分ずらしても、絵がずれるだけ
	Record a = small_record();
	a.setup.borders = kLoops;
	calm(a);  // 乱流の模様は、発生源と一緒にずれない
	a.frames[0].sources[0].x = -80.0f;
	a.frames[0].sources[0].noise_size = 20.0f;
	Record b = a;
	b.frames[0].sources[0].x = 80.0f + 320.0f * 2;
	Simulation first, second;
	double most = 0.0;
	CHECK(ok(first.advance(device, a, 20, error), error) && ok(second.advance(device, b, 20, error), error));  // もっと進めると、わずかな差が大きくなる
	const Pixels p = read(device, first.state().smoke), q = read(device, second.state().smoke);
	for (UINT y = 0; y < p.height; y++)
		for (UINT x = 0; x < p.width; x++) most = std::max(most, static_cast<double>(std::abs(p.at(x, y) - q.at((x + p.width / 2) % p.width, y))));
	std::printf("つながる画面で半分ずらしたときの差 %.4f\n", most);
	CHECK(most < 0.01);

	// つながる端をまたいで流れても、発生源から離れた所には煙が出ない
	Record middle = small_record();
	middle.setup.borders = kLoops;
	middle.setup.preroll = 0.0;
	middle.frames[0].sources[0].y = 0.0f;
	middle.frames[0].sources[0].speed = 600.0f;
	Simulation still_far;
	CHECK(ok(still_far.advance(device, middle, 5, error), error));
	const Pixels early = read(device, still_far.state().smoke);
	float leaked = 0.0f;
	for (UINT x = 0; x < early.width; x++) leaked = std::max({ leaked, early.at(x, 0), early.at(x, early.height - 1) });
	for (UINT y = 0; y < early.height; y++) leaked = std::max({ leaked, early.at(0, y), early.at(early.width - 1, y) });
	CHECK(leaked == 0.0f);

	// 画面の辺の発生源は、その辺からだけ出る（つながる端でも）
	for (const Borders& borders : { Borders{}, kWalls, kLoops }) {
		for (const Edge edge : { Edge::Bottom, Edge::Top, Edge::Left, Edge::Right }) {
			Record r = small_record();
			r.setup.borders = borders;
			auto& source = r.frames[0].sources[0];
			source.kind = SourceKind::Edge;
			source.edge = edge;
			source.speed = source.heat = source.noise = 0.0f;
			Simulation simulation;
			CHECK(ok(simulation.advance(device, r, 1, error), error));
			const Pixels image = read(device, simulation.state().smoke);
			const Grid& g = simulation.solver().grid();
			const auto at = [&](double x, double y) { return image.at(static_cast<UINT>((g.left * g.cell_x + x) / g.texel_x), static_cast<UINT>((g.top * g.cell_y + y) / g.texel_y)); };
			const float sides[] = { at(160, 239), at(160, 0), at(0, 120), at(319, 120) };
			for (int i = 0; i < 4; i++) CHECK(i == static_cast<int>(edge) ? sides[i] > 0.95f : sides[i] < 0.05f);
			CHECK(at(160, 120) == 0.0f);
		}
	}
}

// 設定が続けて変わる間（ドラッグの途中）は短く待ち、止まったら続きを計算する
void test_drag(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	Pool pool;
	Fluid fluid(pool);
	int64_t drawing = 0;
	const auto draw = [&](float x, double seconds, int frame = 1000000) {	 // かかった時間（秒）
		auto record = std::make_shared<Record>(small_record());
		record->frames[0].sources[0].x = x;
		const auto begin = std::chrono::steady_clock::now();
		CHECK(ok(pool.advance(device, fluid, { record, frame, {}, seconds, ++drawing }, error), error) && fluid.simulation.done() == (frame < 10));
		return std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
	};
	const auto near_to = [](double seconds, double right) { return seconds >= right - 0.01 && seconds < right + 0.4; };
	const double first = draw(0.0f, 1.5), again = draw(0.0f, 1.5);	// 途中の絵の続きは0.5秒
	draw(0.0f, 1.5, 2);
	const double changed = draw(1.0f, 1.5);  // 1回変えただけなら、設定のとおり待つ
	const double dragged = draw(2.0f, 1.5), more = draw(3.0f, 1.5), shorter = draw(4.0f, 0.05), stopped = draw(4.0f, 1.5);
	draw(4.0f, 1.5, 2);
	Sleep(1100);
	const double later = draw(5.0f, 1.5);  // 間が空いたら、またふつうに待つ
	std::printf("待った時間：始め %.2f、続き %.2f、1回変えた %.2f、ドラッグ %.2f・%.2f・%.2f、止まった %.2f、間を空けた %.2f 秒\n", first, again, changed, dragged, more, shorter, stopped, later);
	CHECK(near_to(first, 1.5) && near_to(again, 0.5) && near_to(changed, 1.5) && near_to(dragged, 0.2) && near_to(more, 0.2) && near_to(shorter, 0.05) && near_to(stopped, 0.5) && near_to(later, 1.5));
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
				  { "extreme", test_extreme }, { "long", test_long },	 { "smoke", test_smoke }, { "look", test_look }, { "look_light", test_look_light }, { "look_color", test_look_color }, { "look_glow", test_look_glow }, { "look_ink", test_look_ink }, { "look_extreme", test_look_extreme },   { "device", test_device },
				  { "order_busy", test_order_busy }, { "extreme_closed", test_extreme_closed }, { "long_closed", test_long_closed },
				  { "shapes", test_shapes }, { "emission", test_emission }, { "borders", test_borders }, { "drag", test_drag },
				  { "layers", test_layers }, { "pictures", test_pictures },
				  { "solid_pressure", test_solid_pressure }, { "solid_flow", test_solid_flow }, { "solid_move", test_solid_move },
				  { "solid_layer", test_solid_layer }, { "solid_order", test_solid_order }, { "solid_extreme", test_solid_extreme },
				  { "motion_wind", test_motion_wind }, { "motion_edge", test_motion_edge }, { "motion_fields", test_motion_fields }, { "motion_lift", test_motion_lift }, { "motion_decay", test_motion_decay }, { "motion_eddies", test_motion_eddies }, { "motion_speed", test_motion_speed },
				  { "motion_order", test_motion_order }, { "motion_order_solid", test_motion_order_solid }, { "motion_extreme", test_motion_extreme }, { "motion_long", test_motion_long }, { "motion_tunnel", test_motion_tunnel },
				  { "sheet_keep", test_sheet_keep }, { "sheet_bleed", test_sheet_bleed }, { "sheet_melt", test_sheet_melt }, { "sheet_move", test_sheet_move }, { "sheet_order", test_sheet_order }, { "sheet_order_solid", test_sheet_order_solid },
				  { "sheet_extreme", test_sheet_extreme }, { "sheet_long", test_sheet_long }, { "sheet_long_full", test_sheet_long_full }, { "sheet_emit", test_sheet_emit }, { "sheet_emit_order", test_sheet_emit_order },
				  { "fine", test_fine }, { "fine_order", test_fine_order }, { "fine_extreme", test_fine_extreme } };
	for (const auto& t : tests)
		if (argc < 2 || std::any_of(argv + 1, argv + argc, [&](const char* a) { return std::strcmp(a, t.name) == 0; })) t.run(device.Get());
	std::printf("%d ok, %d failed\n", g_passed, g_failed);
	return g_failed == 0 && g_passed > 0 ? 0 : 1;  // 名前の間違いも失敗にする
}

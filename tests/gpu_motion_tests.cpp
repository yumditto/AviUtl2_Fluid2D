// 流れを動かす力（渦・乱流・風・重さ・粘り・広がり・速さ）のテスト
#include <algorithm>
#include <numeric>

#include "core/motion.h"
#include "gpu_test_tools.h"

namespace {

struct Gpu {
	Device device;
	std::wstring error;
	std::optional<StateScope> scope;

	explicit Gpu(ID3D11Device* d3d) {
		CHECK(device.attach(d3d, error));
		scope.emplace(device);
	}
	const Simulation& run(Simulation& s, const Record& r, int frame) {
		CHECK(ok(s.advance(device, r, frame, error), error));
		return s;
	}
	Saved after(const Record& r, int frame) {
		Simulation s;
		run(s, r, frame);
		return save(device, s);
	}
};

// 何も出さず、力もない空気
Record empty_record() {
	Record r = small_record();
	r.frames[0].sources[0].kind = SourceKind::None;
	calm(r);
	return r;
}

// frame ごとに値を入れる
void vary(Record& r, int count, const std::function<void(FrameParams&, int)>& change) {
	r.frames.resize(static_cast<size_t>(count), r.frames[0]);
	for (int i = 0; i < count; i++) change(r.frames[static_cast<size_t>(i)], i);
	r.link_motion();
}

// 流速の、縦か横（axis）の値の範囲。端の壁の辺は見ない
struct Range {
	double low = 1e9, high = -1e9;
};
Range range_of(const Pixels& v, UINT axis) {
	Range r;
	for (UINT y = 1; y + 2 < v.height; y++)
		for (UINT x = 1; x + 2 < v.width; x++) {
			r.low = std::min(r.low, static_cast<double>(v.at(x, y, axis)));
			r.high = std::max(r.high, static_cast<double>(v.at(x, y, axis)));
		}
	return r;
}

// 量の合計、真ん中（px）、横の散らばりの2乗（px²）
struct Spread {
	double sum = 0.0, x = 0.0, y = 0.0, wide = 0.0;
};
Spread spread_of(const Pixels& p, double texel) {
	Spread s;
	double square = 0.0;
	for (UINT y = 0; y < p.height; y++)
		for (UINT x = 0; x < p.width; x++) {
			const double v = p.at(x, y), at = (x + 0.5) * texel;
			s.sum += v;
			s.x += v * at;
			s.y += v * (y + 0.5) * texel;
			square += v * at * at;
		}
	s.x /= s.sum;
	s.y /= s.sum;
	s.wide = square / s.sum - s.x * s.x;
	return s;
}

double turning_rms(const Pixels& v, double cell) {
	std::vector<double> all;
	for (UINT y = 1; y + 2 < v.height; y++)
		for (UINT x = 1; x + 2 < v.width; x++) all.push_back((static_cast<double>(v.at(x, y, 1)) - v.at(x - 1, y, 1) - v.at(x, y, 0) + v.at(x, y - 1, 0)) / cell);
	return rms(all);
}

} // namespace

// 風：何もない空気は、全部が同じ速さで流れる。煙はその分だけ運ばれる。壁で囲むと止まる
void test_motion_wind(ID3D11Device* d3d) {
	Gpu gpu(d3d);
	Record r = empty_record();
	r.frames[0].wind = 200.0;
	r.frames[0].wind_direction = 30.0;
	const auto wind = wind_of(r.frames[0]);
	for (const Borders& borders : { Borders{}, kLoops }) {
		r.setup.borders = borders;
		Simulation s;
		const Pixels v = read(gpu.device, gpu.run(s, r, 20).state().velocity);
		const Range x = range_of(v, 0), y = range_of(v, 1);
		CHECK(x.low > wind[0] - 0.05 && x.high < wind[0] + 0.05 && y.low > wind[1] - 0.05 && y.high < wind[1] + 0.05);
	}
	r.setup.borders = kWalls;
	{
		Simulation s;
		const Pixels v = read(gpu.device, gpu.run(s, r, 20).state().velocity);
		const Range x = range_of(v, 0), y = range_of(v, 1);
		std::printf("壁で囲んだ中の風：横 %.2f〜%.2f、縦 %.2f〜%.2f px/秒\n", x.low, x.high, y.low, y.high);
		CHECK(std::max({ -x.low, x.high, -y.low, y.high }) < 10.0);
	}

	// 途中で風が変わると、空気の全部がすぐ変わる
	r.setup.borders = {};
	Record turned = r;
	vary(turned, 20, [](FrameParams& p, int i) { p.wind = i < 10 ? 100.0 : 300.0, p.wind_direction = i < 10 ? 0.0 : 90.0; });
	{
		Simulation s;
		const Pixels before = read(gpu.device, gpu.run(s, turned, 9).state().velocity), after = read(gpu.device, gpu.run(s, turned, 11).state().velocity);
		const Range x = range_of(before, 0), y = range_of(after, 1), rest = range_of(after, 0);
		CHECK(x.low > 99.9 && x.high < 100.1 && y.low > 299.0 && y.high < 301.0 && rest.low > -1.0 && rest.high < 1.0);
	}

	// 煙の真ん中が、風の速さで動く
	Record puff = empty_record();
	puff.frames[0].wind = 200.0;
	puff.frames[0].fade = 0.0;
	auto& s = puff.frames[0].sources[0];
	s.kind = SourceKind::Point;
	s.timing = Timing::Once, s.start = 0.05f, s.length = 0.0f;
	s.x = -80.0f, s.y = 0.0f, s.heat = 0.0f, s.speed = 0.0f, s.noise = 0.0f;
	Simulation blown;
	const Spread from = spread_of(read(gpu.device, gpu.run(blown, puff, 5).state().smoke), puff.setup.texel), to = spread_of(read(gpu.device, gpu.run(blown, puff, 45).state().smoke), puff.setup.texel);
	const double seconds = 40.0 / puff.setup.rate;
	std::printf("風 200 px/秒で煙が進んだ速さ %.1f px/秒、縦のずれ %.2f px、量 %.4f 倍\n", (to.x - from.x) / seconds, to.y - from.y, to.sum / from.sum);
	CHECK(std::abs((to.x - from.x) / seconds - 200.0) < 2.0 && std::abs(to.y - from.y) < 0.5 && std::abs(to.sum / from.sum - 0.985) < 0.02);  // 量は、小数の丸めで少し減る
}

// 風の中で上がる煙の縁が、くしの歯のようにならないか。隣り合う升目で行ったり来たりする流速が、流れの向きの変わり方に比べて小さいかを見る
void test_motion_edge(ID3D11Device* d3d) {
	Gpu gpu(d3d);
	for (const double wind : { 400.0, 1000.0 }) {
		Record r = small_record();
		r.setup.width = 640;
		r.setup.rate = 30;
		calm(r).frames[0].wind = wind;
		auto& s = r.frames[0].sources[0];
		s.x = -250.0f, s.y = 60.0f, s.noise = 0.0f;
		Simulation simulation;
		const Pixels v = read(gpu.device, gpu.run(simulation, r, 40).state().velocity);
		double rough = 0.0, all = 0.0;
		for (UINT y = 0; y < v.height; y++)
			for (UINT x = 3; x + 3 < v.width; x++) {
				// 3升目までの細かい波だけを残す（なめらかな変わり方は、ほとんど消える）
				const double wave = (v.at(x - 2, y, 1) - 4.0 * v.at(x - 1, y, 1) + 6.0 * v.at(x, y, 1) - 4.0 * v.at(x + 1, y, 1) + v.at(x + 2, y, 1)) / 16.0;
				rough += wave * wave;
				all += v.at(x, y, 1) * v.at(x, y, 1);
			}
		std::printf("風 %.0f px/秒の煙：細かい波は、縦の流れの %.3f%%\n", wind, std::sqrt(rough / all) * 100.0);
		CHECK(std::sqrt(rough / all) < 0.004);  // 直す前は、400で9%、1000で0.6%
	}
}

// 上の向き・重さ・止まる時間
void test_motion_lift(ID3D11Device* d3d) {
	Gpu gpu(d3d);
	Record r = empty_record();
	r.setup.width = r.setup.height = 240;
	auto& p = r.frames[0];
	p.cooling = p.fade = 0.0;
	auto& s = p.sources[0];
	s = SourceParams{ SourceKind::Point };
	s.x = s.y = 0.0f, s.speed = 0.0f, s.noise = 0.0f;
	const auto moved = [&](const Record& one) {	 // 煙の真ん中が、発生源からどれだけ動いたか
		Simulation simulation;
		const Pixels smoke = read(gpu.device, gpu.run(simulation, one, 40).state().smoke);
		const Spread a = spread_of(smoke, one.setup.texel);
		const Grid& g = simulation.solver().grid();
		return std::array{ a.x - g.left * g.cell_x - 120.0, a.y - g.top * g.cell_y - 120.0 };
	};
	const auto up = moved(r);
	p.up = 0.0;
	const auto right = moved(r);
	p.up = 45.0;
	const auto slanted = moved(r);
	std::printf("煙の真ん中：上の向き -90° (%.1f, %.1f)、0° (%.1f, %.1f)、45° (%.1f, %.1f)\n", up[0], up[1], right[0], right[1], slanted[0], slanted[1]);
	CHECK(up[1] < -10.0 && std::abs(up[0]) < 0.5 && std::abs(right[0] + up[1]) < 0.5 && std::abs(right[1]) < 0.5);
	CHECK(slanted[0] > 7.0 && std::abs(slanted[0] - slanted[1]) < 0.5);
	// 重さは、上がる力と反対。同じ強さなら釣り合い、重さだけなら落ちる
	p.up = -90.0;
	p.weight = 1.0;
	const auto level = moved(r);
	p.buoyancy = 0.0;
	const auto heavy = moved(r);
	std::printf("重さ100%%：上がる力100%%で %.1f、0%% で %.1f px 下\n", level[1], heavy[1]);
	CHECK(std::abs(level[1]) < std::abs(up[1]) * 0.15 && heavy[1] > 10.0 && std::abs(heavy[1] + up[1]) < std::abs(up[1]) * 0.1);
}

// 決まった流れから始めて、粘り・止まる時間・広がりが、式のとおりに効くか
void test_motion_decay(ID3D11Device* d3d) {
	Gpu gpu(d3d);
	Device& device = gpu.device;
	constexpr double kPi = 3.14159265358979;
	Record r = empty_record();
	r.setup.borders = kLoops;
	r.setup.width = r.setup.height = 256;
	r.setup.cell = r.setup.texel = 2.0;
	const Grid grid = make_grid(r.setup);
	const auto solver = Solver::share(device, grid, gpu.error);
	FluidState a, b;
	CHECK(solver && ok(a.create(device, grid, gpu.error) && b.create(device, grid, gpu.error), gpu.error));
	const UINT nx = static_cast<UINT>(grid.nx), ny = static_cast<UINT>(grid.ny);
	// 横へ、縦に波打つ速さで流れる空気（そのまま続く流れ）と、丸い煙・熱
	const auto start = [&](double speed) {
		a.clear(device);
		std::vector<float> flow;
		for (UINT y = 0; y <= ny; y++)
			for (UINT x = 0; x <= nx; x++) flow.insert(flow.end(), { static_cast<float>(speed * std::sin(2.0 * kPi * (y + 0.5) / ny)), 0.0f });
		device.context()->UpdateSubresource(a.velocity.texture.Get(), 0, nullptr, flow.data(), (nx + 1) * 8, 0);
		std::vector<uint16_t> smoke, heat;
		for (UINT y = 0; y < ny; y++)
			for (UINT x = 0; x < nx; x++) {
				const uint16_t v = float_to_half(static_cast<float>(std::exp(-(std::pow(x - nx * 0.5 + 0.5, 2.0) + std::pow(y - ny * 0.5 + 0.5, 2.0)) / 50.0)));
				smoke.insert(smoke.end(), { v, 0, 0, 0 });
				heat.insert(heat.end(), { v, 0 });
			}
		device.context()->UpdateSubresource(a.smoke.texture.Get(), 0, nullptr, smoke.data(), nx * 8, 0);
		device.context()->UpdateSubresource(a.heat.texture.Get(), 0, nullptr, heat.data(), nx * 4, 0);
	};
	constexpr int kFrames = 30;	 // 偶数なら、最後は a に入る
	const double time = kFrames / 60.0;
	const auto run = [&](const FrameParams& p) {
		for (int i = 0; i < kFrames; i++) {
			CHECK(ok(solver->use(device, r.setup, p, i + 1, nullptr, gpu.error), gpu.error));
			solver->step_frame(device, i % 2 ? b : a, i % 2 ? a : b);
		}
	};
	const auto speed = [&] { return range_of(read(device, a.velocity), 0).high; };
	FrameParams p = r.frames[0];
	p.buoyancy = p.cooling = p.fade = 0.0;
	start(100.0);
	const double before = speed();
	run(p);
	const double free = speed();
	p.viscosity = 0.6;
	start(100.0);
	run(p);
	const double wave = 2.0 * kPi / 256.0, thick = speed(), right = before * std::exp(-viscosity_of(p) * wave * wave * time);
	p.viscosity = 0.0;
	p.damping = 1.0;
	start(100.0);
	run(p);
	const double damped = speed();
	std::printf("0.5秒後の流れの速さ（始め %.1f）：そのまま %.2f、粘り60 %.2f（式では %.2f）、止まる時間1秒 %.2f（式では %.2f）\n", before, free, thick, right, damped, before * 0.1);
	CHECK(std::abs(free / before - 1.0) < 0.01 && std::abs(thick / right - 1.0) < 0.02 && std::abs(damped / before - 0.1) < 0.002);

	p.damping = 0.0;
	p.diffusion = 0.4;
	start(0.0);
	const Spread smoke = spread_of(read(device, a.smoke), 2.0), heat = spread_of(read(device, a.heat), 2.0);
	run(p);
	const Spread wide = spread_of(read(device, a.smoke), 2.0), warm = spread_of(read(device, a.heat), 2.0);
	const double grown = 2.0 * diffusion_of(p) * time;
	std::printf("広がり40で0.5秒：散らばりの2乗が、煙は %.1f、熱は %.1f 増えた（式では %.1f）。量は %.4f 倍と %.4f 倍\n", wide.wide - smoke.wide, warm.wide - heat.wide, grown, wide.sum / smoke.sum, warm.sum / heat.sum);
	CHECK(std::abs((wide.wide - smoke.wide) / grown - 1.0) < 0.03 && std::abs((warm.wide - heat.wide) / grown - 1.0) < 0.03);
	// 16bitの小数に書くたびに0の方へ丸められるので、60回の書き込みで2%ほど減る
	CHECK(std::abs(wide.sum / smoke.sum - 0.985) < 0.02 && std::abs(warm.sum / heat.sum - 0.985) < 0.02);
}

// 渦と乱流
void test_motion_eddies(ID3D11Device* d3d) {
	Gpu gpu(d3d);
	// 「渦」を強めると、流れの回る速さが上がる
	Record r = small_record();
	calm(r);
	double turning[3];
	for (int i = 0; i < 3; i++) {
		r.frames[0].swirl = i * 0.5;
		Simulation s;
		turning[i] = turning_rms(read(gpu.device, gpu.run(s, r, 50).state().velocity), r.setup.cell);
	}
	std::printf("流れの回る速さの平均：渦0 %.2f、渦50 %.2f、渦100 %.2f /秒\n", turning[0], turning[1], turning[2]);
	CHECK(turning[1] > turning[0] * 1.1 && turning[2] > turning[1] * 1.05);

	// 「煙の中だけ」なら、煙のない空気は動かない。オフなら、全体が動く
	Record still = empty_record();
	still.frames[0].turbulence = 1.0;
	const auto quiet = gpu.after(still, 10);
	CHECK(std::all_of(quiet.velocity.begin(), quiet.velocity.end(), [](float v) { return v == 0.0f; }));
	still.frames[0].turb_inside = false;
	const auto stirred = gpu.after(still, 10);
	CHECK(*std::max_element(stirred.velocity.begin(), stirred.velocity.end()) > 50.0f);

	// 同じシードなら1ビットも違わない。シード・大きさ・細かさ・変化を変えると違う
	Record a = small_record();
	a.frames[0].turbulence = 0.5;
	const Saved one = gpu.after(a, 20);
	CHECK(gpu.after(a, 20) == one);
	const std::pair<double FrameParams::*, double> others[] = { { &FrameParams::turb_seed, 1.0 }, { &FrameParams::turb_size, 150.0 }, { &FrameParams::turb_detail, 2.0 }, { &FrameParams::turb_change, 3.0 } };
	for (const auto& [value, to] : others) {
		Record b = a;
		vary(b, 21, [&](FrameParams& p, int) { p.*value = to; });
		CHECK(gpu.after(b, 20) != one);
	}

	// つながる端をまたいでも、乱流の力がつながっている
	Record loops = still;
	loops.setup.borders = kLoops;
	loops.frames[0].turb_size = 90.0;  // 画面を割り切れない大きさ
	Simulation s;
	gpu.run(s, loops, 0);
	const Pixels f = read(gpu.device, s.solver().forced(gpu.device, s.state()));
	const UINT nx = static_cast<UINT>(s.solver().grid().nx), ny = static_cast<UINT>(s.solver().grid().ny);
	double seam = 0.0, usual = 0.0, most = 0.0;
	for (UINT y = 0; y < ny; y++)
		for (UINT x = 0; x < nx; x++) {
			const double across = std::abs(f.at(x, y, 1) - f.at((x + nx - 1) % nx, y, 1)), down = std::abs(f.at(x, y, 0) - f.at(x, (y + ny - 1) % ny, 0));
			if (x == 0) seam = std::max(seam, across);
			if (y == 0) seam = std::max(seam, down);
			usual = std::max({ usual, x ? across : 0.0, y ? down : 0.0 });
			most = std::max(most, static_cast<double>(std::abs(f.at(x, y, 0))));
		}
	std::printf("つながる端の乱流：となりとの差は、端で %.3f、ほかで %.3f（強さ %.3f）\n", seam, usual, most);
	CHECK(most > 0.0 && seam <= usual * 1.05 && usual < most * 0.5);
	// 乱流の力は、わき出しを作らない
	std::vector<double> d;
	for (UINT y = 0; y < ny; y++)
		for (UINT x = 0; x < nx; x++) d.push_back((static_cast<double>(f.at(x + 1, y, 0)) - f.at(x, y, 0)) / s.solver().grid().cell_x + (static_cast<double>(f.at(x, y + 1, 1)) - f.at(x, y, 1)) / s.solver().grid().cell_y);
	CHECK(rms(d) < most * 1e-3);
}

// 速さ：半分なら2倍のフレームで同じ流れになり、0なら止まる
void test_motion_speed(ID3D11Device* d3d) {
	Gpu gpu(d3d);
	Record r = small_record();
	r.setup.substeps = 2;
	r.setup.rate = 30;
	r.frames[0].cooling = r.frames[0].fade = 0.0;	 // 1フレームに1度だけ効くので、分け方が違うと少し変わる
	Record slow = r;
	r.setup.substeps = 4;
	vary(slow, 40, [](FrameParams& p, int) { p.speed = 0.5; });
	const Saved one = gpu.after(r, 12), half = gpu.after(slow, 24);
	double most = 0.0;
	for (size_t i = 0; i < one.smoke.size(); i++) most = std::max(most, static_cast<double>(std::abs(one.smoke[i] - half.smoke[i])));
	std::printf("速さ50%%の24フレーム目と、100%%の12フレーム目の、煙の差 %.4f\n", most);
	CHECK(most < 0.02 && one.smoke != gpu.after(r, 13).smoke);

	Record stops = r;
	vary(stops, 40, [](FrameParams& p, int i) { p.speed = i >= 10 && i < 20 ? 0.0 : 1.0; });
	Simulation s;
	gpu.run(s, stops, 9);
	const Saved stopped = save(gpu.device, s);
	CHECK(save(gpu.device, gpu.run(s, stops, 19)) == stopped);
	CHECK(save(gpu.device, gpu.run(s, stops, 20)) != stopped);
	// ずっと0なら、始まりの絵のまま
	Record frozen = small_record();
	frozen.setup.preroll = 0.2;
	const Saved first = gpu.after(frozen, 0);
	vary(frozen, 10, [](FrameParams& p, int) { p.speed = 0.0; });
	CHECK(gpu.after(frozen, 9) == first && *std::max_element(first.smoke.begin(), first.smoke.end()) > 0.5f);
}

namespace {

// 動きの項目を全部、フレームごとに変える
Record moving_everything(bool solid) {
	Record r = small_record();
	r.setup.preroll = 0.1;
	r.setup.borders = kTunnel;
	r.setup.solid = solid;
	if (solid) r.frames[0].obstacles[0].kind = ObstacleKind::Circle;
	r.frames[0].obstacles[0].width = 60.0f;
	vary(r, 40, [&](FrameParams& p, int i) {
		p.speed = 0.4 + 0.05 * i;
		p.up = -90.0 + 5.0 * i;
		p.weight = 0.02 * i;
		p.swirl = 0.02 * i;
		p.damping = 5.0;
		p.wind = 10.0 * i;
		p.wind_direction = 9.0 * i;
		p.viscosity = i % 2 ? 0.2 : 0.0;
		p.diffusion = i % 3 ? 0.1 : 0.0;
		p.turbulence = i % 5 ? 0.6 : 0.0;
		p.turb_size = 50.0 + i;
		p.turb_change = 0.1 * i;
		p.turb_detail = 1.0 + 0.1 * i;
		p.turb_inside = i < 15;
		if (solid) p.obstacles[0].x = static_cast<float>(i) * 3.0f - 60.0f;
	});
	return r;
}

} // namespace

void test_motion_order(ID3D11Device* d3d) { check_order(d3d, moving_everything(false)); }
void test_motion_order_solid(ID3D11Device* d3d) { check_order(d3d, moving_everything(true)); }

// 動きの項目を全部いちばん強くしても、値が壊れず、いつまでも速くならない
void test_motion_extreme(ID3D11Device* d3d) {
	Gpu gpu(d3d);
	Record base = small_record();
	base.setup.cell = base.setup.texel = 4.0;
	base.setup.rate = 10;
	base.setup.substeps = 1;
	auto& p = base.frames[0];
	p.buoyancy = p.weight = 10.0;
	p.swirl = p.turbulence = 1.0;
	p.turb_size = 10.0, p.turb_detail = 5.0, p.turb_change = 10.0, p.turb_inside = false;
	p.cooling = p.fade = 0.0;
	p.wind = 5000.0;
	Record fast = base, thick = base, solid = base, looped = base, tiny = base, heavy = base;
	vary(fast, 400, [](FrameParams& q, int i) { q.speed = 4.0, q.wind_direction = i * 37.0; });
	thick.frames[0].viscosity = thick.frames[0].diffusion = 1.0;
	solid.setup.solid = true;
	solid.setup.borders = kWalls;
	solid.frames[0].viscosity = solid.frames[0].diffusion = 1.0;
	solid.frames[0].obstacles[0].kind = ObstacleKind::Circle;
	looped.setup.borders = kLoops;
	tiny.setup.width = 40, tiny.setup.height = 30;  // 広げる幅より小さい画面
	tiny.setup.borders = kLoops;
	tiny.frames[0].viscosity = tiny.frames[0].diffusion = 1.0;
	heavy.frames[0].wind = 0.0, heavy.frames[0].buoyancy = -10.0, heavy.frames[0].turb_size = 2000.0;
	for (const auto& [name, record] : { std::pair("速い", &fast), std::pair("粘る", &thick), std::pair("壁と障害物", &solid), std::pair("つながる", &looped), std::pair("小さい画面", &tiny), std::pair("重い", &heavy) }) {
		record->link_motion();
		const Saved v = gpu.after(*record, 300);
		const auto inside = [](const std::vector<float>& values, float low, float high) {
			return std::all_of(values.begin(), values.end(), [=](float x) { return x >= low && x <= high; });  // NaN なら false
		};
		CHECK(inside(v.velocity, -20000.0f, 20000.0f) && inside(v.heat, 0.0f, 100.0f) && inside(v.smoke, 0.0f, 100.0f));
		std::printf("動きを全部強くした設定（%s）で300フレーム：流速の最大 %.0f px/秒\n", name, *std::max_element(v.velocity.begin(), v.velocity.end()));
	}
}

// 壁にはさまれた風の中に円を置く。「渦」が、壁に沿う逆向きの流れを作らない
void test_motion_tunnel(ID3D11Device* d3d) {
	Gpu gpu(d3d);
	Record r = empty_record();
	r.setup.cell = r.setup.texel = 4.0;
	r.setup.rate = 30;
	r.setup.substeps = 2;
	r.setup.borders = { Border::Loop, Border::Wall, Border::Loop, Border::Wall };
	r.setup.solid = true;
	r.frames[0].swirl = 0.5;
	r.frames[0].wind = 300.0;
	r.frames[0].obstacles[0].kind = ObstacleKind::Circle;
	r.frames[0].obstacles[0].width = 60.0f;
	Simulation s;
	const Pixels v = read(gpu.device, gpu.run(s, r, 450).state().velocity);
	const auto row = [&](UINT y) {
		double sum = 0.0;
		for (UINT x = 0; x + 1 < v.width; x++) sum += v.at(x, y, 0) / (v.width - 1);
		return sum;
	};
	const double top = row(0), next = row(4), bottom = row(v.height - 2), above = row(v.height - 6);
	std::printf("壁にはさまれた風 300 px/秒の、15秒後：上の壁ぎわ %.0f（内側 %.0f）、下の壁ぎわ %.0f（内側 %.0f）px/秒\n", top, next, bottom, above);
	CHECK(top > 150.0 && bottom > 150.0 && top < 500.0 && bottom < 500.0 && next > 150.0 && above > 150.0);
}

// 閉じた画面を、渦と乱流でかき混ぜ続けても、どこまでも速くならない
void test_motion_long(ID3D11Device* d3d) {
	Gpu gpu(d3d);
	Record r = small_record();
	r.setup.cell = r.setup.texel = 4.0;
	r.setup.rate = 30;
	r.setup.substeps = 2;
	r.frames[0].swirl = r.frames[0].turbulence = 1.0;
	r.frames[0].turb_inside = false;
	r.frames[0].turb_size = 100.0;
	for (const Borders& borders : { kWalls, kLoops }) {
		r.setup.borders = borders;
		Simulation s;
		double speed[4];
		for (int i = 0; i < 4; i++) {
			gpu.run(s, r, (i + 1) * 180);
			const Pixels v = read(gpu.device, s.state().velocity);
			speed[i] = rms(std::vector<double>(v.values.begin(), v.values.end()));
		}
		std::printf("渦100・乱れ100でかき混ぜた流速（6秒ごと）：%.0f、%.0f、%.0f、%.0f px/秒\n", speed[0], speed[1], speed[2], speed[3]);
		// 出口も床もない画面では、熱が押す力と、速いほど強い抵抗が釣り合う速さ（√(4000×熱の平均×20000)。熱の平均0.1で約2800）に近づく
		CHECK(speed[3] < 2800.0 && speed[3] < speed[1] * 1.5);
	}
}

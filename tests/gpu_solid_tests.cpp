// 障害物のテスト
#include <algorithm>
#include <random>

#include "gpu_test_tools.h"
#include "sim/look.h"

namespace {

using Distance = std::function<double(double, double)>;	 // 障害物の縁までの距離。内側はマイナス

double box(double x, double y, double half_x, double half_y) {
	const double a = std::abs(x) - half_x, b = std::abs(y) - half_y;
	return std::hypot(std::max(a, 0.0), std::max(b, 0.0)) + std::min(std::max(a, b), 0.0);
}

// 辺の開いている割合（solid_open_cs と同じ決め方）
double open_part(const Distance& away, double x0, double y0, double x1, double y1) {
	double sum = 0.0;
	for (int i = 0; i < 4; i++) {
		const auto at = [&](double t) { return away(x0 + (x1 - x0) * t, y0 + (y1 - y0) * t); };
		const double a = at(i * 0.25), b = at((i + 1) * 0.25);
		sum += a >= 0.0 && b >= 0.0 ? 1.0 : a < 0.0 && b < 0.0 ? 0.0 : std::max(a, b) / (std::abs(a) + std::abs(b));
	}
	const double part = std::max((sum * 0.25 - 0.1) / 0.9, 0.0);
	return part < 0.02 ? 0.0 : part;
}

// 障害物が1つある、小さい画面。発生源は止めておく
Record solid_record(ObstacleKind kind) {
	Record r = small_record();
	r.setup.solid = true;
	auto& o = r.frames[0].obstacles[0];
	o.kind = kind;
	o.width = o.height = 60.0f;
	auto& s = r.frames[0].sources[0];
	s.noise = 0.0f;
	return calm(r);
}

double total(const Pixels& p) {
	double sum = 0.0;
	for (size_t i = 0; i < p.values.size(); i += p.channels) sum += p.values[i];
	return sum;
}

} // namespace

// 障害物があるときの、圧力計算後の残り。細い斜めの壁、すき間のある輪、文字のような形でも、ほぼ1%以下になるか。どんな形でも膨らまないか
void test_solid_pressure(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	std::mt19937 random(1);
	std::uniform_real_distribution<double> noise(-1.0, 1.0);
	const struct {
		int width, height;
		double cell;
		Borders borders;
	} screens[] = { { 960, 540, 2.0, {} }, { 480, 270, 1.0, kWalls }, { 960, 540, 4.0, {} }, { 960, 540, 4.0, kLoops }, { 540, 960, 2.0, kTunnel } };
	for (const auto& screen : screens) {
		Grid g = make_grid(screen.width, screen.height, screen.cell, 1.0, screen.borders);
		g.solid = true;
		const Borders& b = g.borders;
		const double middle_x = g.nx * 0.5 + 0.3, middle_y = g.ny * 0.5 + 0.4, unit = g.nx / 100.0;
		std::vector<std::array<double, 3>> dots;
		for (int i = 0; i < 60; i++) dots.push_back({ (noise(random) + 1.0) * 0.5 * g.nx, (noise(random) + 1.0) * 0.5 * g.ny, (1.0 + noise(random) * 0.7) * unit * 2.0 });
		const auto slanted = [=](double x, double y, double half_x, double half_y) {
			x -= middle_x, y -= middle_y;
			return box(x * 0.94 + y * 0.342, y * 0.94 - x * 0.342, half_x, half_y);
		};
		const auto pattern = [&dots](double x, double y, double size, double level) {
			const auto value = [&dots](double i, double j) {
				const double v = std::sin(i * 12.9898 + j * 78.233 + dots[0][0]) * 43758.5453;
				return v - std::floor(v);
			};
			const double i = std::floor(x / size), j = std::floor(y / size), fx = x / size - i, fy = y / size - j;
			return std::lerp(std::lerp(value(i, j), value(i + 1, j), fx), std::lerp(value(i, j + 1), value(i + 1, j + 1), fx), fy) - level;
		};
		const struct {
			const char* name;
			Distance away;
			double allowed = 0.01;	// 圧力の残りの割合の上限
		} shapes[] = {
			{ "円", [=](double x, double y) { return std::hypot(x - middle_x, y - middle_y) - 8.0 * unit; } },
			{ "細い斜めの壁", [=](double x, double y) { return slanted(x, y, 25.0 * unit, 0.75); } },
			{ "升目3つの斜めの壁", [=](double x, double y) { return slanted(x, y, 25.0 * unit, 1.5); } },
			{ "すき間のある輪", [=](double x, double y) { return std::max(std::abs(std::hypot(x - middle_x, y - middle_y) - 12.0 * unit) - 1.5, -box(x - middle_x, y - middle_y + 12.0 * unit, 3.0 * unit, 5.0)); } },
			{ "たくさんの丸", [=](double x, double y) {
				double least = 1e9;
				for (const auto& d : dots) least = std::min(least, std::hypot(x - d[0], y - d[1]) - d[2]);
				return least;
			} },
			{ "文字のような線", [=](double x, double y) {
				double least = 1e9;
				for (int i = -3; i <= 3; i++) least = std::min({ least, box(x - middle_x - i * 12.0 * unit, y - middle_y, 1.2, 9.0 * unit), box(x - middle_x - i * 12.0 * unit - 3.0 * unit, y - middle_y - (i % 3) * 4.0 * unit, 3.0 * unit, 1.2) });
				return least;
			}, 0.03 },
			// 開いた所が枝分かれして、細く続いたり切れたりする形。粗い段での扱いがまずいと、解くほど値が膨らむ
			{ "でたらめな模様", [=](double x, double y) { return pattern(x, y, 2.5, 0.42); }, 0.04 },
			{ "でたらめな模様（大きめ）", [=](double x, double y) { return pattern(x, y, 5.5, 0.5); }, 0.04 },
		};
		Multigrid m;
		CHECK(ok(m.prepare(device, g, error), error));
		const size_t nx = static_cast<size_t>(g.nx), ny = static_cast<size_t>(g.ny);
		const double share_x = g.cell * g.cell / (g.cell_x * g.cell_x), share_y = g.cell * g.cell / (g.cell_y * g.cell_y);
		for (const auto& shape : shapes) {
			std::vector<uint16_t> pixels;
			std::vector<std::array<double, 2>> open;
			for (int y = 0; y <= g.ny; y++)
				for (int x = 0; x <= g.nx; x++) {
					// つながる端では、両側の辺が同じ物
					const double fx = b.left == Border::Loop && x == g.nx ? 0.0 : x, fy = b.top == Border::Loop && y == g.ny ? 0.0 : y;
					for (const double v : { open_part(shape.away, fx, fy, fx, fy + 1.0), open_part(shape.away, fx, fy, fx + 1.0, fy) }) pixels.push_back(float_to_half(static_cast<float>(v)));
				}
			device.context()->UpdateSubresource(m.open().texture.Get(), 0, nullptr, pixels.data(), static_cast<UINT>(nx + 1) * 4, 0);
			m.spread_open(device);
			const Pixels a = read(device, m.open());
			// 升目の4辺の、差に掛ける数と、となりの番号
			struct Side {
				double k;
				size_t to;
				bool flip;	// 流れ出る端の外は、内側の逆の値
			};
			const auto side = [&](int x, int y, int dx, int dy) {
				const int face_x = x + std::max(dx, 0), face_y = y + std::max(dy, 0);
				const double k = a.at(static_cast<UINT>(face_x), static_cast<UINT>(face_y), dx ? 0 : 1) * (dx ? share_x : share_y);
				int i = x + dx, j = y + dy;
				const Border border = i < 0 ? b.left : i >= g.nx ? b.right : j < 0 ? b.top : j >= g.ny ? b.bottom : Border::Loop;
				if (border != Border::Loop) return Side{ border == Border::Open ? k : 0.0, static_cast<size_t>(y) * nx + static_cast<size_t>(x), true };
				i = (i + g.nx) % g.nx;
				j = (j + g.ny) % g.ny;
				return Side{ k, static_cast<size_t>(j) * nx + static_cast<size_t>(i), false };
			};
			// p に圧力の式を当てはめた物
			const auto apply = [&](const std::vector<double>& p, std::vector<double>& out) {
				out.assign(nx * ny, 0.0);
				for (int y = 0; y < g.ny; y++)
					for (int x = 0; x < g.nx; x++) {
						const size_t here = static_cast<size_t>(y) * nx + static_cast<size_t>(x);
						double sum = 0.0, all = 0.0;
						for (const Side& s : { side(x, y, -1, 0), side(x, y, 1, 0), side(x, y, 0, -1), side(x, y, 0, 1) }) {
							sum += s.k * ((s.flip ? -1.0 : 1.0) * p[s.to] - p[here]);
							all += s.k * (s.flip ? 2.0 : 1.0);
						}
						out[here] = all == 0.0 ? 0.0 : sum;	 // ふさがった升目には、圧力を置かない
					}
			};
			// 一様な流れが障害物に当たったときの右辺と、でたらめな圧力から作った右辺を混ぜる（どちらも、閉じた所での合計は0）
			std::vector<double> made(nx * ny), right;
			for (size_t i = 0; i < made.size(); i++) made[i] = 0.1 * noise(random) + 2.0 * std::sin(6.0 * static_cast<double>(i % nx) / static_cast<double>(nx)) * std::cos(5.0 * static_cast<double>(i / nx) / static_cast<double>(ny));
			apply(made, right);
			std::vector<float> values(nx * ny);
			for (int y = 0; y < g.ny; y++)
				for (int x = 0; x < g.nx; x++) {
					const auto flow = [&](int fx, int fy, UINT axis) {	// 壁の上の辺は通れない
						const bool wall = axis == 0 ? (fx == 0 && b.left == Border::Wall) || (fx == g.nx && b.right == Border::Wall) : (fy == 0 && b.top == Border::Wall) || (fy == g.ny && b.bottom == Border::Wall);
						return wall ? 0.0 : (axis == 0 ? 8.0 : 5.0) * a.at(static_cast<UINT>(fx), static_cast<UINT>(fy), axis);
					};
					const size_t here = static_cast<size_t>(y) * nx + static_cast<size_t>(x);
					right[here] += flow(x + 1, y, 0) - flow(x, y, 0) + flow(x, y + 1, 1) - flow(x, y, 1);
					values[here] = static_cast<float>(right[here]);
				}
			device.context()->UpdateSubresource(m.right().texture.Get(), 0, nullptr, values.data(), static_cast<UINT>(nx) * 4, 0);
			std::string text;
			double left_over = 0.0;
			for (const int cycles : { 1, 2, 8, Multigrid::kSolidCycles }) {
				m.solve(device, cycles);
				const Pixels p = read(device, m.pressure());
				std::vector<double> residual;
				apply({ p.values.begin(), p.values.end() }, residual);
				for (size_t i = 0; i < residual.size(); i++) residual[i] = residual[i] == 0.0 && p.values[i] == 0.0f ? 0.0 : residual[i] - right[i];
				left_over = rms(residual) / rms(right);
				if (cycles == 8) CHECK(left_over < 0.02);	 // くり返せば、どんな形でも答えに近づく
				char one[32];
				std::snprintf(one, sizeof(one), " %.3f%%", left_over * 100.0);
				text += one;
			}
			std::printf("障害物「%s」：端 %d%d%d%d、升目 %dx%d、圧力の残り%s\n", shape.name, static_cast<int>(b.left), static_cast<int>(b.top), static_cast<int>(b.right), static_cast<int>(b.bottom), g.nx, g.ny, text.c_str());
			CHECK(left_over < shape.allowed);
		}
	}
}

// 流れが障害物をよけるか。縁を横切らず、壁の向こうへ漏れず、「すべり」が効くか
void test_solid_flow(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	// 箱の中を、細い斜めの壁で上下に仕切る。下で出した煙は、上へは行かない
	Record split = solid_record(ObstacleKind::Box);
	split.setup.borders = kWalls;
	split.frames[0].fade = 0.0;
	auto& wall = split.frames[0].obstacles[0];
	wall.width = 600.0f, wall.height = 3.0f, wall.angle = 20.0f;
	auto& source = split.frames[0].sources[0];
	source.speed = 500.0f, source.timing = Timing::Once, source.length = 0.3f;
	Simulation s;
	CHECK(ok(s.advance(device, split, 19, error), error));
	const double before = total(read(device, s.state().smoke));
	CHECK(ok(s.advance(device, split, 60, error), error));
	const Pixels smoke = read(device, s.state().smoke), flow = read(device, s.solver().flow()), open = read(device, s.solver().open());
	const Grid& g = s.solver().grid();
	double leaked = 0.0, below = 0.0;
	for (UINT y = 0; y < smoke.height; y++)
		for (UINT x = 0; x < smoke.width; x++) {
			const double px = (x + 0.5) * g.texel_x - 160.0, py = (y + 0.5) * g.texel_y - 120.0, side = py * 0.9397 - px * 0.3420;
			(side < 0.0 ? leaked : below) += smoke.at(x, y);
		}
	std::printf("壁の向こうへ漏れた煙 %.4f%%、煙の量 %.3f 倍\n", leaked / below * 100.0, below / before);
	CHECK(below > 100.0 && leaked < below * 1e-3 && below / before > 0.9 && below / before < 1.1);
	// 升目ごとの、出入りの差（開いている所だけ）
	std::vector<double> out, speed;
	for (UINT y = 0; y + 1 < flow.height; y++)
		for (UINT x = 0; x + 1 < flow.width; x++) {
			const auto through = [&](UINT i, UINT j, UINT axis) { return static_cast<double>(flow.at(i, j, axis)) * open.at(i, j, axis); };
			out.push_back(through(x + 1, y, 0) - through(x, y, 0) + through(x, y + 1, 1) - through(x, y, 1));
			speed.push_back(std::hypot(through(x, y, 0), through(x, y, 1)));
		}
	std::printf("障害物のある流れ：出入りの差は、流速の %.3f%%\n", rms(out) / rms(speed) * 100.0);
	CHECK(rms(speed) > 10.0 && rms(out) < rms(speed) * 0.01);

	// 円の真上へ吹き付ける。縁に沿った速さは、すべり100%なら速いまま、0%なら障害物と同じ（0）に近づく
	double along[2] = {};
	for (const float slip : { 1.0f, 0.0f }) {
		Record r = solid_record(ObstacleKind::Circle);
		r.frames[0].obstacles[0].slip = slip;
		r.frames[0].sources[0].x = 30.0f, r.frames[0].sources[0].size = 60.0f, r.frames[0].sources[0].speed = 400.0f, r.frames[0].sources[0].heat = 0.0f;
		Simulation round;
		CHECK(ok(round.advance(device, r, 30, error), error));
		const Pixels v = read(device, round.solver().flow()), a = read(device, round.solver().open());
		const Grid& gr = round.solver().grid();
		double across = 0.0;
		int count = 0;
		for (UINT y = 0; y + 1 < v.height; y++)
			for (UINT x = 0; x + 1 < v.width; x++) {
				const double px = (x + 0.5 - gr.left) * gr.cell - 160.0, py = (y + 0.5 - gr.top) * gr.cell - 120.0, away = std::hypot(px, py);
				if (std::abs(away - 31.0) > 1.0) continue;
				const double vx = 0.5 * (v.at(x, y, 0) + v.at(x + 1, y, 0)), vy = 0.5 * (v.at(x, y, 1) + v.at(x, y + 1, 1));
				across += std::abs((vx * px + vy * py) / away);
				along[slip > 0.5f ? 0 : 1] += std::abs((vy * px - vx * py) / away);
				count++;
			}
		across /= count;
		along[slip > 0.5f ? 0 : 1] /= count;
		std::printf("すべり %.0f%%：円の縁に沿う速さ %.0f、横切る速さ %.1f px/秒\n", slip * 100.0f, along[slip > 0.5f ? 0 : 1], across);
		CHECK(across < along[0] * 0.1);
		// ふさがった辺は、止まっている障害物と同じ速さ（広げた流れの、縁を横切る向き）
		const Pixels image = read(device, round.state().smoke);
		Look look;
		Device::Texture target;
		CHECK(ok(device.create_texture(320, 240, DXGI_FORMAT_R16G16B16A16_FLOAT, target, error), error));
		CHECK(ok(look.draw(device, round.solver(), round.state(), View::Result, {}, target.texture.Get(), error), error));
		const Pixels result = read(device, target);
		CHECK(ok(look.draw(device, round.solver(), round.state(), View::Obstacle, {}, target.texture.Get(), error), error));
		const Pixels shape = read(device, target);
		double inside = 0.0, most = 0.0;
		for (UINT y = 0; y < 240; y++)
			for (UINT x = 0; x < 320; x++) {
				const double away = std::hypot(x + 0.5 - 160.0, y + 0.5 - 120.0) - 30.0;
				if (away < -0.5) inside = std::max(inside, static_cast<double>(result.at(x, y, 3)));
				most = std::max(most, std::abs(shape.at(x, y) - std::clamp(0.5 - away, 0.0, 1.0)));
			}
		CHECK(inside == 0.0 && most < 0.01);
	}
	CHECK(along[1] < along[0] * 0.6);

	// 角が升目の途中にあると、そこだけ狭い辺ができる。そこから、どこまでも速い流れが噴き出さないか（直す前は 2400）
	double fastest = 0.0;
	for (const float edge : { 0.4f, 2.4f, 3.0f, 3.3f, 3.6f }) {
		Record r = solid_record(ObstacleKind::Box);
		auto& o = r.frames[0].obstacles[0];
		o.x = -60.0f + edge * 0.5f, o.y = -30.0f + edge * 0.5f, o.width = 200.0f + edge, o.height = 40.0f + edge;
		auto& bottom = r.frames[0].sources[0];
		bottom.kind = SourceKind::Edge, bottom.speed = 120.0f, bottom.heat = 0.375f;
		Simulation corner;
		CHECK(ok(corner.advance(device, r, 60, error), error));
		const Pixels v = read(device, corner.state().velocity);
		double most = 0.0;
		for (UINT y = 0; y + 1 < v.height; y++)
			for (UINT x = 0; x + 1 < v.width; x++) most = std::max(most, static_cast<double>(std::hypot(v.at(x, y, 0), v.at(x, y, 1))));
		std::printf("角の狭い所（升目からのずれ %.1f px）：いちばん速い所 %.0f px/秒\n", edge, most);
		fastest = std::max(fastest, most);
	}
	CHECK(fastest < 900.0);
}

// 動く障害物が、まわりの空気と煙を押すか
void test_solid_move(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	// 止まった空気の中で円が動き始めたときの、まわりの流れ（式の答えがある）
	Record r = solid_record(ObstacleKind::Circle);
	r.frames[0].sources[0].kind = SourceKind::None;
	r.frames.resize(20, r.frames[0]);
	const auto flow_at = [&](const Record& record, double px, double py, UINT axis) {  // 3フレーム目の、円の真ん中からの位置での流速
		Simulation s;
		CHECK(ok(s.advance(device, record, 3, error), error));
		const Pixels v = read(device, s.solver().flow());
		const Grid& g = s.solver().grid();
		const double x = (px + 160.0 + record.at(3).obstacles[0].x) / g.cell + g.left - (axis == 0 ? 0.0 : 0.5), y = (py + 120.0) / g.cell + g.top - (axis == 0 ? 0.5 : 0.0);
		const UINT i = static_cast<UINT>(x), j = static_cast<UINT>(y);
		const double fx = x - i, fy = y - j;
		return std::lerp(std::lerp(static_cast<double>(v.at(i, j, axis)), static_cast<double>(v.at(i + 1, j, axis)), fx), std::lerp(static_cast<double>(v.at(i, j + 1, axis)), static_cast<double>(v.at(i + 1, j + 1, axis)), fx), fy);
	};
	Record moving = r, growing = r, turning = r;
	for (size_t i = 0; i < r.frames.size(); i++) {
		moving.frames[i].obstacles[0].x = static_cast<float>(i) * 2.0f;	 // 120px/秒
		growing.frames[i].obstacles[0].width = 54.0f + static_cast<float>(i) * 2.0f;  // 半径が60px/秒で大きくなる。3フレーム目で半径30
		turning.frames[i].obstacles[0].angle = static_cast<float>(i) * 30.0f;
	}
	for (Record* record : { &moving, &growing, &turning }) record->link_motion();
	const double right = 120.0 * 900.0 / (45.0 * 45.0);	 // 速さ×半径²÷距離²
	const double ahead = flow_at(moving, 45.0, 0.0, 0), behind = flow_at(moving, -45.0, 0.0, 0), beside = flow_at(moving, 0.0, 45.0, 0);
	const double grown = flow_at(growing, 45.0, 0.0, 0), grown_up = flow_at(growing, 0.0, -45.0, 1), turned = flow_at(turning, 0.0, 45.0, 0);
	std::printf("動く円：前 %.1f、後ろ %.1f、横 %.1f（式では %.1f、%.1f、%.1f）\n", ahead, behind, beside, right, right, -right);
	std::printf("大きくなる円：右 %.1f、上 %.1f（式では %.1f、%.1f）。回る円：%.1f（式では 0）\n", grown, grown_up, 60.0 * 30.0 / 45.0, -60.0 * 30.0 / 45.0, turned);
	const auto near_to = [](double v, double answer) { return std::abs(v / answer - 1.0) < 0.15; };
	CHECK(near_to(ahead, right) && near_to(behind, right) && near_to(beside, -right));
	CHECK(near_to(grown, 40.0) && near_to(grown_up, -40.0) && std::abs(turned) < 1.0);

	// 煙の塊の中を、円が通り抜ける。煙は押しのけられて、量は変わらない
	Record sweep = r;
	sweep.frames.resize(60, sweep.frames[0]);
	for (size_t i = 0; i < sweep.frames.size(); i++) {
		auto& f = sweep.frames[i];
		f.fade = 0.0;
		f.sources[0].kind = SourceKind::Box;
		f.sources[0].timing = Timing::Once;
		f.sources[0].length = 0.01f;
		f.sources[0].x = f.sources[0].y = 0.0f, f.sources[0].width = f.sources[0].height = 80.0f;
		f.sources[0].speed = f.sources[0].heat = 0.0f;
		f.obstacles[0].width = 30.0f;
		f.obstacles[0].x = -100.0f + 4.0f * static_cast<float>(i);
	}
	sweep.link_motion();
	Simulation s;
	const auto visible = [&](int frame) {  // 障害物の外の煙
		CHECK(ok(s.advance(device, sweep, frame, error), error));
		const Pixels p = read(device, s.state().smoke);
		const Grid& g = s.solver().grid();
		double sum = 0.0;
		for (UINT y = 0; y < p.height; y++)
			for (UINT x = 0; x < p.width; x++) {
				const double px = (x + 0.5) * g.texel_x - g.left * g.cell_x - 160.0 - sweep.at(frame).obstacles[0].x, py = (y + 0.5) * g.texel_y - g.top * g.cell_y - 120.0;
				if (std::hypot(px, py) > 15.0) sum += p.at(x, y);
			}
		return sum;
	};
	const double first = visible(3), during = visible(25), after = visible(55);
	std::printf("円が通り抜ける前と比べた煙の量：途中 %.3f 倍、あと %.3f 倍\n", during / first, after / first);
	CHECK(first > 1000.0 && during / first > 0.93 && during / first < 1.07 && after / first > 0.93 && after / first < 1.07);
}

// 絵の障害物：円を描いた絵が、円の障害物と同じ形になるか。拡大・回転・裏返し・反転・輝度
void test_solid_layer(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	Pictures pictures;
	// 80×60 の絵の右上に、半径12の円。外は、輝度だけ暗い色を置く
	const auto image = paint(device, 80, 60, [&](double x, double y) {
		const float a = static_cast<float>(std::clamp(0.5 + 12.0 - std::hypot(x * 80.0 - 55.0, y * 60.0 - 20.0), 0.0, 1.0));
		return std::array<float, 4>{ a, a, a, a };
	});
	const auto bright = paint(device, 80, 60, [&](double x, double y) {
		const float a = static_cast<float>(0.1 + 0.8 * std::clamp(0.5 + 12.0 - std::hypot(x * 80.0 - 55.0, y * 60.0 - 20.0), 0.0, 1.0));
		return std::array<float, 4>{ a, a, a, 1.0f };
	});
	CHECK(ok(pictures.add(device, 1, image.Get(), Channel::Alpha, 1.0, -1, error) && pictures.add(device, 2, bright.Get(), Channel::Luma, 1.0, -1, error), error));
	const auto faces = [&](const Record& r) {
		Simulation s;
		CHECK(ok(s.advance(device, std::make_shared<Record>(r), 1, {}, error, Simulation::kNoLimit, &pictures), error) && s.done());
		return read(device, s.solver().open());
	};
	const struct {
		const char* name;
		float scale_x, scale_y, angle;
		bool luma;
	} cases[] = { { "等倍", 1.0f, 1.0f, 0.0f, false }, { "拡大と回転", 2.5f, 2.5f, 30.0f, false }, { "裏返し", -1.5f, 1.5f, -100.0f, false }, { "輝度", 2.0f, 2.0f, 0.0f, true } };
	for (const auto& c : cases) {
		Record layer = solid_record(ObstacleKind::Layer), circle = solid_record(ObstacleKind::Circle);
		auto& o = layer.frames[0].obstacles[0];
		o.picture = c.luma ? 2 : 1;
		o.channel = c.luma ? Channel::Luma : Channel::Alpha;
		o.body = 1;
		o.x = 10.3f, o.y = -20.6f, o.width = c.scale_x, o.height = c.scale_y, o.angle = c.angle;
		auto& same = circle.frames[0].obstacles[0];
		const float turn = c.angle * 3.14159265f / 180.0f, qx = 15.0f * c.scale_x, qy = -10.0f * c.scale_y;
		same.x = o.x + qx * std::cos(turn) - qy * std::sin(turn);
		same.y = o.y + qx * std::sin(turn) + qy * std::cos(turn);
		same.width = 24.0f * std::abs(c.scale_x);
		const Pixels a = faces(layer), b = faces(circle);
		double different = 0.0, closed = 0.0, closed_right = 0.0;
		for (size_t i = 0; i < a.values.size(); i++) {
			different += std::abs(a.values[i] - b.values[i]);
			closed += 1.0 - a.values[i];
			closed_right += 1.0 - b.values[i];
		}
		std::printf("絵の障害物（%s）：円の障害物と違う辺は %.2f%%、ふさがった量は %.3f 倍\n", c.name, different / closed_right * 100.0, closed / closed_right);
		CHECK(a.values.size() == b.values.size() && different / closed_right < 0.02 && std::abs(closed / closed_right - 1.0) < 0.01);
		o.invert = true;
		const Pixels d = faces(layer);
		double both = 0.0;	 // 反転すると、開いた所とふさがった所が入れ替わる
		for (size_t i = 0; i < a.values.size(); i++) both = std::max(both, static_cast<double>(std::min(a.values[i], d.values[i])));
		CHECK(both < 0.6 && d.values.front() == 0.0f && d.values.back() == 0.0f);
	}

	// 丸い入れ物の中へ、強く吹き出す。縁を速く流れる煙が、くしの歯のようにならない
	Record bowl = solid_record(ObstacleKind::Layer);
	bowl.setup.borders = kWalls;
	auto& hole = bowl.frames[0].obstacles[0];
	const auto disc = paint(device, 220, 220, [](double x, double y) {
		const float a = static_cast<float>(std::clamp(0.5 + 108.0 - std::hypot(x - 0.5, y - 0.5) * 220.0, 0.0, 1.0));
		return std::array<float, 4>{ a, a, a, a };
	});
	CHECK(ok(pictures.add(device, 3, disc.Get(), Channel::Alpha, 1.0, -1, error), error));
	hole.picture = 3, hole.body = 1, hole.width = hole.height = 1.0f, hole.invert = true;
	bowl.setup.preroll = 0.5;
	bowl.frames[0].buoyancy = 5.0;	// これより強いと流れが乱れ、わずかな違いで、でこぼこの値が大きく変わる
	auto& jet = bowl.frames[0].sources[0];
	jet.y = 60.0f, jet.size = 20.0f, jet.blur = 10.0f, jet.speed = 400.0f;
	Simulation s;
	double most = 0.0;
	for (const int frame : { 10, 15, 20, 25 }) {
		CHECK(ok(s.advance(device, std::make_shared<Record>(bowl), frame, {}, error, Simulation::kNoLimit, &pictures), error) && s.done());
		const Pixels smoke = read(device, s.state().smoke);
		double rough = 0.0;
		for (const double r : { 104.0, 102.0, 100.0 }) {
			// 縁に沿って1pxごとに読み、前後7つの平均との差を見る
			std::vector<double> line, differ;
			for (double t = 0.0; t < 3.14159265; t += 1.0 / r) {
				const double x = 160.0 - r * std::cos(t) - 0.5, y = 120.0 - r * std::sin(t) - 0.5, fx = x - std::floor(x), fy = y - std::floor(y);
				const auto at = [&](int i, int j) { return static_cast<double>(smoke.at(static_cast<UINT>(x) + static_cast<UINT>(i), static_cast<UINT>(y) + static_cast<UINT>(j))); };
				line.push_back((at(0, 0) * (1.0 - fx) + at(1, 0) * fx) * (1.0 - fy) + (at(0, 1) * (1.0 - fx) + at(1, 1) * fx) * fy);
			}
			for (size_t i = 3; i + 3 < line.size(); i++) {
				double sum = 0.0;
				for (size_t k = i - 3; k <= i + 3; k++) sum += line[k] / 7.0;
				differ.push_back(line[i] - sum);
			}
			rough = std::max(rough, rms(differ));
		}
		std::printf("縁を流れる煙のでこぼこ（%d フレーム目）：%.4f\n", frame, rough);
		most = std::max(most, rough);
	}
	CHECK(most < 0.08);  // 発生源を少しずつずらしても0.025〜0.040。縁の近くの歩みを分けないと、0.09〜0.13になる
}

// 動く障害物があっても、どの順番で計算しても1ビットも違わない
void test_solid_order(ID3D11Device* d3d) {
	Record r = solid_record(ObstacleKind::Circle);
	r.setup.preroll = 0.1;
	r.setup.borders = kTunnel;
	auto& f = r.frames[0];
	f.sources[0].noise = 0.3f;
	f.sources[0].speed = 300.0f;
	f.obstacles[1].kind = ObstacleKind::Box;
	f.obstacles[1].slip = 0.3f;
	f.obstacles[1].width = 100.0f, f.obstacles[1].height = 6.0f, f.obstacles[1].y = 40.0f;
	f.obstacles[2].kind = ObstacleKind::Box;  // 動かない
	f.obstacles[2].x = -100.0f;
	r.frames.resize(40, f);
	for (size_t i = 0; i < r.frames.size(); i++) {
		const float t = static_cast<float>(i);
		auto& o = r.frames[i].obstacles;
		o[0].x = t * 9.0f - 60.0f;	// 途中で右の端を越えて、左から出る
		o[0].width = 40.0f + t;
		o[1].angle = t * 5.0f;
	}
	r.link_motion();
	check_order(d3d, r);
}

// 極端な障害物でも、値が壊れない
void test_solid_extreme(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	constexpr int kFrames = 120;
	Record base = solid_record(ObstacleKind::Circle);
	base.setup.cell = 4.0;
	base.setup.rate = 10;
	base.setup.substeps = 1;
	base.frames[0].buoyancy = 10.0;
	base.frames[0].sources[0].speed = 5000.0f, base.frames[0].sources[0].radial = 5000.0f, base.frames[0].sources[0].heat = 10.0f;
	Record fast = base, full = base, trapped = base, tiny = base;
	fast.frames.resize(kFrames, fast.frames[0]);
	for (size_t i = 0; i < fast.frames.size(); i++) {
		auto& o = fast.frames[i].obstacles;
		o[0].x = (i % 2 ? 1.0f : -1.0f) * 150.0f;
		o[1].kind = o[2].kind = ObstacleKind::Box;
		o[1].width = 400.0f, o[1].height = 20.0f, o[1].angle = static_cast<float>(i) * 170.0f;
		o[2].width = o[2].height = i % 3 ? 1.0f : 5000.0f;
		o[2].slip = 0.0f;
	}
	fast.link_motion();
	full.frames[0].obstacles[0].width = 5000.0f;  // 画面の全部
	trapped.setup.borders = kWalls;	 // 放射で吹き出す発生源を、すき間なく囲む
	for (int k = 0; k < 4; k++) {
		auto& o = trapped.frames[0].obstacles[static_cast<size_t>(k)];
		o.kind = ObstacleKind::Box;
		o.x = k == 0 ? -60.0f : k == 1 ? 60.0f : 0.0f, o.y = 80.0f + (k == 2 ? -60.0f : k == 3 ? 60.0f : 0.0f);
		o.width = k < 2 ? 10.0f : 130.0f, o.height = k < 2 ? 130.0f : 10.0f;
	}
	tiny.frames[0].obstacles[0].width = 1.0f;
	for (const auto& [name, record] : { std::pair("速く動く", &fast), std::pair("画面の全部", &full), std::pair("囲まれた発生源", &trapped), std::pair("小さい", &tiny) }) {
		Simulation s;
		CHECK(ok(s.advance(device, *record, kFrames, error), error));
		const Saved v = save(device, s);
		const auto inside = [](const std::vector<float>& values, float low, float high) {
			return std::all_of(values.begin(), values.end(), [=](float x) { return x >= low && x <= high; });  // NaN なら false
		};
		CHECK(inside(v.velocity, -20000.0f, 20000.0f) && inside(v.heat, 0.0f, 100.0f) && inside(v.smoke, 0.0f, 100.0f));
		std::printf("極端な障害物（%s）で%dフレーム：流速の最大 %.0f px/秒\n", name, kFrames, *std::max_element(v.velocity.begin(), v.velocity.end()));
	}
}

// 絵づくり（見た目だけの設定）のテスト。流れは1回だけ計算し、設定を変えて何度も描く
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <utility>

#include "gpu_test_tools.h"
#include "sim/look.h"

namespace {

// 影も立体感もない、煙の量のままの絵
LookParams flat() {
	LookParams p;
	p.shadow = p.relief = 0.0;
	return p;
}

// 1つの流体を計算して、いろいろな設定で描く
struct Studio {
	Device& device;
	Simulation simulation;
	Look look;
	ComPtr<ID3D11Texture2D> target;
	std::wstring error;

	Studio(Device& d, const Record& record, int frame, Pictures* pictures = nullptr) : device(d) {
		CHECK(ok(simulation.advance(device, std::make_shared<Record>(record), frame, {}, error, Simulation::kNoLimit, pictures), error) && simulation.done());
		target = create_image(device.device(), static_cast<UINT>(record.setup.width), static_cast<UINT>(record.setup.height), D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_UNORDERED_ACCESS);
	}
	Pixels draw(const LookParams& params) {
		Pixels out;
		CHECK(ok(look.draw(device, simulation.solver(), simulation.state(), View::Result, params, target.Get(), error) && read_texture(device, target.Get(), out, error), error));
		return out;
	}
};

// まっすぐ立ちのぼる、ムラのない煙。左右で同じ形になる
Record straight() {
	Record r = small_record();
	calm(r);
	r.frames[0].sources[0].noise = 0.0f;
	return r;
}

double sum_of(const Pixels& p, UINT channel, UINT from = 0, UINT to = std::numeric_limits<UINT>::max()) {
	double sum = 0.0;
	for (UINT y = 0; y < p.height; y++)
		for (UINT x = from; x < std::min(p.width, to); x++) sum += p.at(x, y, channel);
	return sum;
}
double worst(const Pixels& a, const Pixels& b) {
	double most = 0.0;
	for (size_t i = 0; i < a.values.size(); i++) most = std::max(most, static_cast<double>(std::abs(a.values[i] - b.values[i])));
	return most;
}
// 左右を逆にした b との、いちばん大きい差
double mirrored(const Pixels& a, const Pixels& b) {
	double most = 0.0;
	for (UINT y = 0; y < a.height; y++)
		for (UINT x = 0; x < a.width; x++) most = std::max(most, static_cast<double>(std::abs(a.at(x, y) - b.at(a.width - 1 - x, y))));
	return most;
}
// 全部が0以上で、most を超えないか（NaN もだめ）
bool within(const Pixels& p, float most) {
	return std::all_of(p.values.begin(), p.values.end(), [&](float v) { return v >= 0.0f && v <= most; });
}

} // namespace

// 光と影
void test_look_light(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	Studio studio(device, straight(), 40);
	const Pixels plain = studio.draw(flat()), shaded = studio.draw({});
	const UINT w = plain.width, h = plain.height;

	// 影と立体感がなければ、煙の量と発生源の色だけで決まる
	const Pixels smoke = read(device, studio.simulation.state().smoke);
	const Grid& g = studio.simulation.solver().grid();
	double away = 0.0, other = 0.0;
	for (UINT y = 0; y < h; y++)
		for (UINT x = 0; x < w; x++) {
			const double alpha = 1.0 - std::exp(-3.0 * smoke.at(x + static_cast<UINT>(g.left * 2), y + static_cast<UINT>(g.top * 2)));
			away = std::max({ away, std::abs(plain.at(x, y, 3) - alpha), std::abs(plain.at(x, y, 0) - alpha) });
			other = std::max(other, static_cast<double>(std::abs(shaded.at(x, y, 3) - plain.at(x, y, 3))));
		}
	std::printf("影も立体感もない絵の、式との差 %.5f。影を付けたときの、不透明度の差 %.5f\n", away, other);
	CHECK(away < 1e-3 && other == 0.0);
	CHECK(within(shaded, 1.0f) && sum_of(shaded, 0) < 0.95 * sum_of(plain, 0));

	// ライトのある側が明るい。反対から照らすと、左右が逆の絵になる
	for (const auto& [shadow, relief] : { std::pair(1.0, 0.0), std::pair(0.0, 1.0) }) {
		LookParams right = flat();
		right.shadow = shadow;
		right.relief = relief;
		right.light_direction = 0.0;
		LookParams left = right;
		left.light_direction = 180.0;
		const Pixels a = studio.draw(right), b = studio.draw(left);
		const double most = mirrored(a, b), own = mirrored(plain, plain);  // 煙そのものも、少しだけ左右で違う
		const double bright = sum_of(a, 0, w / 2) / sum_of(plain, 0, w / 2), dark = sum_of(a, 0, 0, w / 2) / sum_of(plain, 0, 0, w / 2);
		std::printf("右から照らした明るさ（影 %.0f・立体感 %.0f）：右半分 %.2f、左半分 %.2f。左右を逆にした差 %.4f（煙そのものは %.4f）\n", shadow, relief, bright, dark, most, own);
		CHECK(bright > dark + 0.1 && most < own + 0.02);
	}

	// 濃いほど、影の色に近づく。ライトがなければ、全部が影の色
	LookParams none;
	none.shadow_color = { 0.1f, 0.2f, 0.3f };
	none.light_strength = 0.0;
	const Pixels night = studio.draw(none);
	const UINT x = w / 2, y = h / 2 + 80;  // 発生源の真ん中
	for (UINT c = 0; c < 3; c++) CHECK(std::abs(night.at(x, y, c) - 0.1f * static_cast<float>(c + 1) * night.at(x, y, 3)) < 2e-3f);
	// 1より明るいライトは、そのまま1を超える
	LookParams strong = flat();
	strong.light_strength = 4.0;
	strong.light_color = { 1.0f, 0.5f, 0.25f };
	const Pixels day = studio.draw(strong);
	CHECK(std::abs(day.at(x, y, 0) - 4.0f * plain.at(x, y, 0)) < 0.01f && std::abs(day.at(x, y, 2) - plain.at(x, y, 0)) < 0.01f && day.at(x, y, 3) == plain.at(x, y, 3));
}

// 色、縁、コントラスト
void test_look_color(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	Studio studio(device, straight(), 40);
	const Pixels plain = studio.draw(flat());
	const UINT x = plain.width / 2, y = plain.height / 2 + 80;	// 発生源の真ん中。煙の量は1

	LookParams graded = flat();
	graded.coloring = Coloring::Amount;
	graded.gradient[0] = { { 1.0f, 0.0f, 0.0f }, 0.0f };
	graded.gradient[1] = { { 0.0f, 1.0f, 0.0f }, 0.5f };
	graded.gradient[2] = { { 0.0f, 0.0f, 1.0f }, 1.0f };
	const Pixels amount = studio.draw(graded);
	CHECK(amount.at(x, y, 2) > 0.9f && amount.at(x, y, 0) < 0.01f);
	graded.gradient_width = 2.0;  // 幅を2倍にすると、量1が真ん中の色になる
	const Pixels wide = studio.draw(graded);
	CHECK(wide.at(x, y, 1) > 0.9f && wide.at(x, y, 2) < 0.05f);
	graded.gradient_width = 1.0;
	double red = 0.0;	// 薄い所は、始めの色
	for (UINT j = 0; j < plain.height; j++)
		for (UINT i = 0; i < plain.width; i++)
			if (const float a = amount.at(i, j, 3); a > 0.01f && a < 0.1f) red = std::max(red, 1.0 - static_cast<double>(amount.at(i, j, 0) / a));
	CHECK(red < 0.1);
	graded.coloring = Coloring::Heat;
	const Pixels heat = studio.draw(graded);
	graded.coloring = Coloring::Speed;
	const Pixels speed = studio.draw(graded);
	CHECK(heat.at(x, y, 2) > 0.8f && worst(heat, amount) > 0.3 && worst(speed, amount) > 0.3 && worst(speed, heat) > 0.3);
	for (const Pixels* p : { &amount, &wide, &heat, &speed })
		for (UINT i = 0; i < p->width; i++) CHECK(p->at(i, y, 3) == plain.at(i, y, 3));	 // 塗り方で、濃さは変わらない

	// 縁の柔らかさ：半透明の画素の数で見る
	const auto edge = [](const Pixels& p) {
		int count = 0;
		for (size_t i = 3; i < p.values.size(); i += 4) count += p.values[i] > 0.05f && p.values[i] < 0.9f;
		return count;
	};
	LookParams edged = flat();
	edged.softness = 0.0;
	const Pixels crisp = studio.draw(edged);
	edged.softness = 1.0;
	const Pixels soft = studio.draw(edged);
	edged.softness = 0.499;
	const Pixels below = studio.draw(edged);
	edged.softness = 0.501;
	const Pixels above = studio.draw(edged);
	std::printf("半透明の画素：はっきり %d、そのまま %d、柔らかい %d。50の前後での差 %.4f・%.4f\n", edge(crisp), edge(plain), edge(soft), worst(below, plain), worst(above, plain));
	CHECK(edge(crisp) < edge(plain) / 3 && edge(soft) > edge(plain) * 3 / 2);
	CHECK(worst(below, plain) < 0.02 && worst(above, plain) < 0.02);  // 50の前後で、急に変わらない

	// コントラスト：上げると、薄い所はより薄く、濃い所はより濃い
	LookParams sharp = flat();
	sharp.contrast = 2.0;
	const Pixels strong = studio.draw(sharp);
	sharp.contrast = 0.0;
	const Pixels weak = studio.draw(sharp);
	bool thinner = true;
	for (size_t i = 3; i < plain.values.size(); i += 4)
		if (plain.values[i] < 0.5f) thinner = thinner && strong.values[i] <= plain.values[i] && weak.values[i] >= plain.values[i];
	CHECK(thinner && strong.at(x, y, 3) > plain.at(x, y, 3) && weak.at(x, y, 3) < plain.at(x, y, 3));
	CHECK(weak.at(2, 2, 3) == 0.0f);  // 煙のない所は、透明のまま
}

// 露出と、光のにじみ
void test_look_glow(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	Record round = straight();	// 発生源の丸だけ
	round.frames[0].sources[0].y = 0.0f;
	round.frames[0].sources[0].speed = round.frames[0].sources[0].heat = 0.0f;
	Studio studio(device, round, 1);
	LookParams look = flat();
	look.colors[0] = { 1.0f, 0.5f, 0.0f };
	const Pixels plain = studio.draw(look);
	look.exposure = 4.0;
	const Pixels exposed = studio.draw(look);
	const UINT x = plain.width / 2, y = plain.height / 2;
	CHECK(std::abs(exposed.at(x, y, 0) - 4.0f * plain.at(x, y, 0)) < 0.01f && exposed.at(x, y, 3) == plain.at(x, y, 3));

	look.exposure = 1.0;
	look.glow = 1.0;
	double before = 0.0, last_far = 0.0;
	for (const double size : { 1.0, 10.0, 40.0, 100.0 }) {
		look.glow_size = size;
		const Pixels glowing = studio.draw(look);
		double added = 0.0, far_light = 0.0, lopsided = 0.0;
		bool covered = true;
		for (UINT j = 0; j < plain.height; j++)
			for (UINT i = 0; i < plain.width; i++) {
				added += glowing.at(i, j, 0) - plain.at(i, j, 0);
				if (std::hypot(i - 159.5, j - 119.5) > 60.0) far_light += glowing.at(i, j, 0);
				lopsided = std::max(lopsided, static_cast<double>(std::abs(glowing.at(i, j, 0) - glowing.at(plain.width - 1 - i, j, 0))));
				covered = covered && glowing.at(i, j, 3) >= plain.at(i, j, 3) && glowing.at(i, j, 3) <= 1.0f && (plain.at(i, j, 3) > 0.0f || std::abs(glowing.at(i, j, 3) - glowing.at(i, j, 0)) < 1e-3f);
			}
		std::printf("にじみの広さ %.0f：足した光 %.0f、60pxより遠くの光 %.1f、左右の差 %.4f\n", size, added, far_light, lopsided);
		CHECK(covered && lopsided < 0.01 && far_light >= last_far && within(glowing, 2.5f));
		CHECK(before == 0.0 || std::abs(added / before - 1.0) < 0.15);	// 広げても、光の量はあまり変わらない
		before = added;
		last_far = far_light;
	}
	CHECK(last_far > 100.0);
}

// インクと絵の具
void test_look_ink(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	using Color = LookParams::Color;
	constexpr Color kBlue{ 0x20 / 255.0f, 0x60 / 255.0f, 1.0f }, kYellow{ 1.0f, 0xd0 / 255.0f, 0x20 / 255.0f };
	Record one = straight(), two = one;
	two.frames[0].sources[1] = two.frames[0].sources[0];  // 同じ所から、2つの色が同じだけ出る
	Studio single(device, one, 20), both(device, two, 20);
	const auto wet = [](Style style, Color a, Color b = {}) {
		LookParams p;
		p.style = style;
		p.colors[0] = a, p.colors[1] = b;
		p.bleed = p.pool = 0.0;
		return p;
	};
	const UINT x = 160, y = 200;  // 発生源の真ん中。それぞれの煙の量は1
	const auto seen = [&](const Pixels& p) { return Color{ p.at(x, y, 0) / p.at(x, y, 3), p.at(x, y, 1) / p.at(x, y, 3), p.at(x, y, 2) / p.at(x, y, 3) }; };
	const auto apart = [](Color a, Color b) { return std::max({ std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b) }); };
	const auto green = [](Color c) { return c.g > 1.2f * c.r && c.g > 1.2f * c.b; };

	// 青と黄は、インクでも絵の具でも緑になる。煙では、光の色が混ざって緑にならない
	for (const auto& [a, b] : { std::pair(kBlue, kYellow), std::pair(Color{ 0.0f, 0.0f, 1.0f }, Color{ 1.0f, 1.0f, 0.0f }) }) {
		const Color ink = seen(both.draw(wet(Style::Ink, a, b))), paint = seen(both.draw(wet(Style::Paint, a, b))), smoke = seen(both.draw([&] { auto p = flat(); p.colors[0] = a, p.colors[1] = b; return p; }()));
		std::printf("青と黄：インク (%.2f %.2f %.2f)、絵の具 (%.2f %.2f %.2f)、煙 (%.2f %.2f %.2f)\n", ink.r, ink.g, ink.b, paint.r, paint.g, paint.b, smoke.r, smoke.g, smoke.b);
		CHECK(green(paint) && paint.g > 0.45f && !green(smoke));
		if (a.g > 0.0f) CHECK(green(ink));
	}
	// 絵の具は、1色だけなら選んだ色のまま。「吸収」で、薄い色にも深い色にもなる
	double most = 0.0;
	for (const Color c : { kBlue, kYellow, Color{ 1.0f, 1.0f, 1.0f }, Color{ 0.0f, 0.0f, 0.0f }, Color{ 1.0f, 0.0f, 0.0f }, Color{ 0.0f, 1.0f, 0.0f }, Color{ 0.5f, 0.5f, 0.5f }, Color{ 0.8f, 0.3f, 0.6f } })
		most = std::max<double>(most, apart(seen(single.draw(wet(Style::Paint, c))), c));
	std::printf("1色の絵の具の、選んだ色との差 %.4f\n", most);
	CHECK(most < 0.02);
	const auto sum = [](Color c) { return c.r + c.g + c.b; };
	for (const Style style : { Style::Ink, Style::Paint }) {
		auto p = wet(style, kBlue);
		const Pixels normal = single.draw(p);
		p.absorb = 0.0;
		const Color none = seen(single.draw(p));
		p.absorb = 3.0;
		const Color deep = seen(single.draw(p));
		CHECK(none.r > 0.97f && none.g > 0.97f && none.b > 0.97f && sum(deep) < 0.9f * sum(seen(normal)));
		// 縁のたまり：縁の内側だけが濃い。にじみ：縁がずれて、少し広がる
		p.absorb = 1.0;
		p.pool = 1.0;
		const Pixels edged = single.draw(p);
		const auto on_white = [&](const Pixels& image, UINT i) { return image.at(i, y, 0) + image.at(i, y, 1) + image.at(i, y, 2) + 3.0f * (1.0f - image.at(i, y, 3)); };
		UINT darker = 0;
		for (UINT i = 0; i < normal.width; i++)
			if (on_white(edged, i) < on_white(normal, i) - 0.1f) darker++;
		std::printf("縁のたまり100%%で濃くなった幅 %u px、真ん中の色の差 %.3f\n", darker, apart(seen(edged), seen(normal)));
		CHECK(darker > 2 && darker < 40 && apart(seen(edged), seen(normal)) < 0.05f);
		p.pool = 0.0;
		p.bleed = 1.0;
		const Pixels spread = single.draw(p);
		const double ratio = sum_of(spread, 3) / sum_of(normal, 3);
		std::printf("にじみ100%%の、不透明度の合計の比 %.3f、画素の差 %.2f\n", ratio, worst(spread, normal));
		CHECK(ratio > 0.9 && ratio < 1.4 && worst(spread, normal) > 0.3);
	}
	CHECK(worst(single.draw(wet(Style::Ink, {})), single.draw(wet(Style::Ink, {}))) == 0.0);
	// 光と影・コントラスト・柔らかさは、インクと絵の具には効かない
	auto plain = wet(Style::Paint, kBlue), lit = plain;
	lit.contrast = 3.0, lit.softness = 1.0, lit.shadow = lit.relief = 1.0, lit.light_strength = 5.0;
	CHECK(worst(single.draw(plain), single.draw(lit)) == 0.0);

	// 絵の色を使う発生源も、色を選んだ発生源と同じに混ざる
	Pictures pictures;
	const auto picture = paint(device, 40, 40, [&](double, double) { return std::array<float, 4>{ kYellow.r, kYellow.g, kYellow.b, 1.0f }; });
	CHECK(ok(pictures.add(device, 1, picture.Get(), Channel::Color, 1.0, -1, error), error));
	Record from_picture = two;
	auto& s = from_picture.frames[0].sources[1];
	s.kind = SourceKind::Layer, s.picture = 1, s.width = s.height = 2.0f, s.blur = 0.0f;
	s.channel = Channel::Alpha;
	Studio chosen(device, from_picture, 1, &pictures);
	s.channel = Channel::Color;
	from_picture.setup.tint = true;
	Studio tinted(device, from_picture, 1, &pictures);
	for (const Style style : { Style::Ink, Style::Paint }) {
		const double away = worst(chosen.draw(wet(style, kBlue, kYellow)), tinted.draw(wet(style, kBlue, { 1.0f, 0.0f, 1.0f })));
		std::printf("絵の色を使うときと、色を選んだときの差 %.4f\n", away);
		CHECK(away < 0.02);
	}
}

// 端の値をどう組み合わせても、NaN や、とても大きい値にならない。障害物があっても、つながる端でも
void test_look_extreme(ID3D11Device* d3d) {
	Device device;
	std::wstring error;
	CHECK(device.attach(d3d, error));
	const StateScope scope(device);
	for (const bool solid : { false, true }) {
		Record r = small_record();
		r.setup.solid = solid;
		r.setup.borders = solid ? kLoops : Borders{};
		r.setup.texel = solid ? 2.0 : 1.0;
		if (solid) r.frames[0].obstacles[0] = { ObstacleKind::Circle };
		r.frames[0].sources[0].smoke = 10.0f;
		Studio studio(device, r, 25);
		const Saved state = save(device, studio.simulation);
		for (int i = 0; i < 96; i++) {
			const auto pick = [&](int bit, double a, double b) { return i >> bit & 1 ? a : b; };
			LookParams p;
			p.density = pick(0, 10.0, 0.0);
			p.style = static_cast<Style>(i / 32);
			p.absorb = pick(1, 4.0, 0.0), p.bleed = pick(2, 1.0, 0.0), p.pool = pick(3, 1.0, 0.0);
			p.contrast = pick(1, 4.0, 0.0);
			p.softness = pick(2, 1.0, 0.0);
			p.shadow = p.relief = pick(3, 1.0, 0.5);
			p.light_strength = pick(4, 10.0, 0.0);
			p.exposure = pick(4, 100.0, 0.01);
			p.glow = pick(5, 10.0, 0.0);
			p.glow_size = pick(3, 500.0, 1.0);
			p.coloring = static_cast<Coloring>(i % 4);
			p.gradient_width = pick(2, 0.01, 10.0);
			const Pixels image = studio.draw(p);
			CHECK(within(image, 65504.0f));
			for (size_t k = 3; k < image.values.size(); k += 4) {
				if (image.values[k] <= 1.0f) continue;
				CHECK(false && "不透明度が1を超えた");
				break;
			}
		}
		CHECK(save(device, studio.simulation) == state && studio.simulation.computed() == 25);	// 見た目だけでは、計算し直さない
	}

	// つながる画面で横にずらした煙は、絵もずれるだけ（影とにじみも、端をまたぐ）
	Record a = straight();
	a.setup.borders = kLoops;
	a.frames[0].sources[0].x = -80.0f;
	Record b = a;
	b.frames[0].sources[0].x = 48.0f;	 // 縮めた絵の、いちばん粗い画素（64px）の整数倍だけずらす
	LookParams p;
	p.glow = 1.0;
	p.light_direction = 0.0;
	const Pixels one = Studio(device, a, 15).draw(p), two = Studio(device, b, 15).draw(p);
	double most = 0.0;
	for (UINT y = 0; y < one.height; y++)
		for (UINT x = 0; x < one.width; x++) most = std::max(most, static_cast<double>(std::abs(one.at(x, y) - two.at((x + 128) % one.width, y))));
	std::printf("つながる画面でずらしたときの、絵の差 %.4f\n", most);
	CHECK(most < 0.03);
}

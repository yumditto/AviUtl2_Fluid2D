// 障害物の形と動き。位置と距離は px（画面の左上から）
// F2D_SOLID を付けて作るシェーダー（障害物があるときに使う）だけで、中身が入る
#ifndef SOLIDS_HLSLI
#define SOLIDS_HLSLI
#include "fluid.hlsli"
#ifdef F2D_SOLID

// core/obstacles.h の Solid と同じ並び
struct Solid {
	float2 at;		// 真ん中
	float2 extent;	// 半分の大きさ。円は半径、絵はまわりの余白も入れた大きさ（マイナスは裏返し）
	float2 way;		// 向き（cos と sin）
	float2 move;	// 動く速さ（px/秒）
	float2 grow;	// 大きくなる速さ（今の大きさに対する、1秒の割合）。障害物の向きで測る
	float spin;		// 回る速さ（ラジアン/秒）
	float grip;		// すべらない割合
	int kind;
	float side;		// 絵の内側が障害物なら1、外側なら-1
	float2 unused_solid;
};
cbuffer Solids : register(b3) { Solid solids[4]; };
// 絵の縁までの距離（px。内側はマイナス。sim/shape.h が作る）
Texture2D<float> shape0 : register(t8);
Texture2D<float> shape1 : register(t9);
Texture2D<float> shape2 : register(t10);
Texture2D<float> shape3 : register(t11);
// 升目の辺の、開いている割合（x は左の辺、y は上の辺）。solid_open_cs が作る
Texture2D<float2> open : register(t3);

static const int kShape = 1, kDisc = 2, kBlock = 3;
static const float kNowhere = 1e6;

// 障害物の真ん中から p への、近い方の道のり。つながる端では、端をまたいだ所にもある
float2 from_middle(Solid s, float2 p) {
	const float2 d = p - s.at, period = float2(cells) * cell;
	return low == kLoop ? d - period * round(d / period) : d;
}
float2 turn_back(Solid s, float2 v) { return float2(v.x * s.way.x + v.y * s.way.y, v.y * s.way.x - v.x * s.way.y); }
float2 turn(Solid s, float2 v) { return float2(v.x * s.way.x - v.y * s.way.y, v.x * s.way.y + v.y * s.way.x); }

float shape_texel(uint k, int2 i) {
	float v = 0.0;
	if (k == 0) v = shape0[i];
	else if (k == 1) v = shape1[i];
	else if (k == 2) v = shape2[i];
	else v = shape3[i];
	return v;
}
int2 shape_size(uint k) {
	uint2 a, b, c, d;
	shape0.GetDimensions(a.x, a.y);
	shape1.GetDimensions(b.x, b.y);
	shape2.GetDimensions(c.x, c.y);
	shape3.GetDimensions(d.x, d.y);
	return int2(k == 0 ? a : k == 1 ? b : k == 2 ? c : d);
}
// k 番目の絵の、縁までの距離。q は障害物の向きで測った位置
float shape_distance(uint k, Solid s, float2 q) {
	const float2 e = abs(s.extent), near_q = clamp(q, -e, e);
	const int2 count = shape_size(k);
	const float2 at = clamp((near_q / s.extent * 0.5 + 0.5) * float2(count) - 0.5, 0.0, float2(count - 1));
	const int2 i = min(int2(at), count - 2);
	const float2 f = at - float2(i);
	const float v = blend(float4(shape_texel(k, i), shape_texel(k, i + int2(1, 0)), shape_texel(k, i + int2(0, 1)), shape_texel(k, i + 1)), f);
	const float away = length(q - near_q);	// 画像の外では、確かに離れている分だけを答える
	return s.side * (away > 0.0 ? max(v - away, away) : v);
}
// k 番目の障害物の縁までの距離（内側はマイナス）
float solid_distance(uint k, float2 p) {
	const Solid s = solids[k];
	if (s.kind == 0) return kNowhere;
	const float2 q = turn_back(s, from_middle(s, p));
	if (s.kind == kDisc) return length(q) - s.extent.x;
	if (s.kind == kShape) return shape_distance(k, s, q);
	const float2 d = abs(q) - s.extent;
	return length(max(d, 0.0)) + min(max(d.x, d.y), 0.0);
}
// いちばん近い障害物の縁までの距離と、その番号
float solid_nearest(float2 p, out uint which) {
	float least = kNowhere;
	which = 0;
	[loop] for (uint k = 0; k < 4; k++) {
		const float away = solid_distance(k, p);
		which = away < least ? k : which;
		least = min(least, away);
	}
	return least;
}
float solid_nearest(float2 p) {
	uint k;
	return solid_nearest(p, k);
}
// k 番目の障害物の、p での速さ（px/秒）
float2 solid_velocity(uint k, float2 p) {
	const Solid s = solids[k];
	const float2 d = from_middle(s, p);
	return s.move + s.spin * float2(-d.y, d.x) + turn(s, turn_back(s, d) * s.grow);
}
// k 番目の障害物から離れる向き
float2 way_out(uint k, float2 p) {
	float2 d = 0.0;
	[loop] for (int i = 0; i < 4; i++) {	 // 右・左・下・上
		const float2 side = (i < 2 ? float2(1.0, 0.0) : float2(0.0, 1.0)) * ((i & 1) == 0 ? 1.0 : -1.0);
		d += side * solid_distance(k, p + side * 0.25 * size);
	}
	return d / max(length(d), 1e-6);
}
// 升目 c の左の辺を横切る、障害物の速さ（x）と、上の辺の速さ（y）
float2 solid_at_faces(int2 c) {
	const float2 p = to_screen(float2(c)), a = p + float2(0.0, 0.5 * cell.y), b = p + float2(0.5 * cell.x, 0.0);
	uint ka, kb;
	solid_nearest(a, ka);
	solid_nearest(b, kb);
	return stop_at_walls(c, float2(solid_velocity(ka, a).x, solid_velocity(kb, b).y));
}

// 流れに乗って time 秒進んだ位置（fluid.hlsli の trace と同じ）。障害物の中からは、縁から始める
// 途中で障害物に浅く入ったら縁へ押し出し（縁に沿ってすべる）、突き抜けるなら、当たった所で止まる
float2 travel(Texture2D<float2> image, float2 p, float time) {
	uint k;
	float2 s = to_screen(p);
	float away = solid_nearest(s, k);
	if (away < 0.0) {
		s -= way_out(k, s) * away;
		p = inside(s / cell + origin);
		away = 0.0;
	}
	// 縁の近くの流速は、升目ごとに少し波打っている。1歩が升目より長いと、いつも波の同じ所を踏んでずれが積もり、煙の縁がくしの歯のようになる
	// 縁の近くだけは、升目より短い歩みに分ける
	int steps = 1;
	[branch] if (away < 4.0 * size) steps = clamp(int(ceil(length(velocity_at(image, p)) * abs(time) / size * 1.5)), 1, 8);
	float2 end = p;
	[branch] if (steps == 1) end = drift(image, p, time);
	else [loop] for (int n = 0; n < steps; n++) end = trace(image, end, time / float(steps));
	const float2 way = way_to(p, end);
	// 障害物も一緒に動いているので、障害物から見た道のりで当たるかを調べる
	const float2 seen = way * cell - solid_velocity(k, s) * time;
	const float far = length(seen);
	if (far <= away || far < 1e-3) return end;
	const float shortest = max(0.5 * size / far, 0.125);
	float t = 0.0;
	[loop] for (int i = 0; i < 8 && t < 1.0; i++) {
		const float next = min(t + max(away / far, shortest), 1.0);
		const float there = solid_nearest(s + seen * next, k);
		if (there < 0.0) {
			t = lerp(t, next, max(away, 0.0) / max(max(away, 0.0) - there, 1e-6));
			const float2 last = s + seen;
			const float depth = solid_nearest(last, k);
			const float2 up = way_out(k, last);
			if (depth > -2.0 * size && dot(up, way_out(k, s + seen * t)) > 0.5) return inside(end + up * max(-depth, 0.0) / cell);
			break;
		}
		t = next;
		away = there;
	}
	return inside(p + way * t);
}
#define F2D_ONE_BY_ONE [loop]	 // 中に travel があるくり返しに付ける。並べて書くと、シェーダーが大きくなりすぎる

// 縁から least（px）より近いか、障害物の中なら、離す
float2 clear_of_solids(float2 p, float least) {
	uint k;
	const float2 s = to_screen(p);
	const float away = solid_nearest(s, k);
	return away < least ? inside(p + way_out(k, s) * (least - away) / cell) : p;
}

// 障害物のこれより奥には、煙も熱も置かない（浅い所には、縁の値を広げておく）
bool deep_inside(float2 p) { return solid_nearest(to_screen(p)) < -4.0 * size; }

#else
#define F2D_ONE_BY_ONE [unroll]
float2 travel(Texture2D<float2> image, float2 p, float time) { return drift(image, p, time); }
float2 clear_of_solids(float2 p, float least) { return p; }
bool deep_inside(float2 p) { return false; }
#endif

// p から time 秒戻った位置（back）と、進んだ位置（ahead）
void travel_both(Texture2D<float2> image, float2 p, float time, out float2 back, out float2 ahead) {
	back = ahead = 0.0;
	F2D_ONE_BY_ONE for (int i = 0; i < 2; i++) {
		const float2 to = travel(image, p, i == 0 ? -time : time);
		back = i == 0 ? to : back;
		ahead = to;
	}
}
#endif

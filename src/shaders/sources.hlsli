// 発生源の形と、出す物の強さ
#ifndef SOURCES_HLSLI
#define SOURCES_HLSLI
#include "fluid.hlsli"

// core/emission.h の Emitter と同じ並び。位置は画面の左上からの px
struct Source {
	float4 bounds;	// 出す物が届く範囲（左・上・右・下）
	float2 a, b;	// 位置。b は、線の終点、四角と絵の半分の大きさ、画面の辺では内側への向き
	float2 a0, b0;	// この回の始めの位置
	float radius, blur, angle, angle0;	// 絵の radius は、色も持つなら1
	float2 move_a, move_b;	// 発生源の動きが伝える速さ（px/秒）
	float smoke, heat;
	float expand;	// 1秒にどれだけ膨らむか
	float spin;		// 回る速さ（ラジアン/秒）
	float noise, noise_scale, noise_time, noise_seed;
	float2 push;	// 勢い（px/秒）
	int kind;
	float active;
};
cbuffer Sources : register(b1) { Source sources[4]; };
// 発生源1〜4の絵（sim/stamp.h が作る）。色も持つなら rgb が色×濃さ、a が濃さ。なければ x が濃さ
Texture2D<float4> picture0 : register(t4);
Texture2D<float4> picture1 : register(t5);
Texture2D<float4> picture2 : register(t6);
Texture2D<float4> picture3 : register(t7);

static const int kPoint = 1, kLine = 2, kRing = 3, kBox = 4, kEdge = 5, kLayer = 6;

// 0〜1 のでたらめな数
float random(uint3 p, uint seed) {
	uint h = p.x * 0x8da6b343u + p.y * 0xd8163841u + p.z * 0xcb1ab31fu + seed * 0x9e3779b1u;
	h = (h ^ (h >> 15)) * 0x2c1b3c6du;
	h = (h ^ (h >> 12)) * 0x297a2d39u;
	h ^= h >> 15;
	return float(h >> 8) / 16777216.0;
}
// なめらかに変わる、0〜1 のでたらめな模様
float smooth_noise(float3 p, uint seed) {
	const float3 cell_of = floor(p), f = p - cell_of;
	const float3 w = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);
	const uint3 i = uint3(int3(cell_of));
	float4 v[2];
	for (uint z = 0; z < 2; z++)
		v[z] = float4(random(i + uint3(0, 0, z), seed), random(i + uint3(1, 0, z), seed), random(i + uint3(0, 1, z), seed), random(i + uint3(1, 1, z), seed));
	return lerp(blend(v[0], w.xy), blend(v[1], w.xy), w.z);
}

// 線分 a-b の、p にいちばん近い所（0〜1）
float nearest(float2 p, float2 a, float2 b) {
	const float2 d = b - a;
	return saturate(dot(p - a, d) / max(dot(d, d), 1e-6));
}
float2 rotate(float2 v, float angle) {
	float s, c;
	sincos(angle, s, c);
	return float2(v.x * c - v.y * s, v.x * s + v.y * c);
}

// この回の途中（t は 0〜1）の位置にあるときの、線と四角の縁までの距離（px。内側はマイナス）
float distance_at(Source s, float2 p, float t) {
	const float2 a = lerp(s.a0, s.a, t);
	if (s.kind == kLine) {
		const float2 b = lerp(s.b0, s.b, t);
		return length(p - lerp(a, b, nearest(p, a, b))) - s.radius;
	}
	const float2 q = abs(rotate(p - a, -lerp(s.angle0, s.angle, t))) - s.b;
	return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0);
}

// 発生源の縁までの距離（px）と、そのときの t。動いているときは、この回に通った跡の全部から測る。spacing より細い所は太くする
float2 source_distance(Source s, float2 p, float spacing) {
	const float t = nearest(p, s.a0, s.a);
	if (s.kind == kPoint) return float2(length(p - lerp(s.a0, s.a, t)) - max(s.radius, spacing * 0.5), t);
	if (s.kind == kRing) {
		// 跡のどこかで輪がここを通ったら0
		const float closest = length(p - lerp(s.a0, s.a, t)), farthest = max(length(p - s.a0), length(p - s.a));
		return float2(max(max(closest - s.radius, s.radius - farthest), 0.0), t);
	}
	if (s.kind == kEdge) return float2(min(dot(p - s.a, s.b), dot(p - s.a0, s.b)), 1.0);
	if (all(s.a == s.a0) && all(s.b == s.b0 || s.kind == kBox) && s.angle == s.angle0) return float2(distance_at(s, p, 1.0), 1.0);
	// 跡の中で、いちばん近くを通る時を絞り込む（距離は t について谷が1つの形）
	float from = 0.0, to = 1.0;
	for (int i = 0; i < 8; i++) {
		const float third = (to - from) / 3.0;
		const bool later = distance_at(s, p, from + third) > distance_at(s, p, to - third);
		from = later ? from + third : from;
		to = later ? to : to - third;
	}
	const float3 times = float3(0.5 * (from + to), 0.0, 1.0);
	float2 best = float2(distance_at(s, p, times.x), times.x);
	for (int k = 1; k < 3; k++) {
		const float away = distance_at(s, p, times[k]);
		if (away < best.x) best = float2(away, times[k]);
	}
	return best;
}

// k 番目の絵の画素。外は0
float4 picture_texel(uint k, int2 i) {
	if (k == 0) return picture0[i];
	if (k == 1) return picture1[i];
	return k == 2 ? picture2[i] : picture3[i];
}
int2 picture_size(uint k) {
	uint2 a, b, c, d;
	picture0.GetDimensions(a.x, a.y);
	picture1.GetDimensions(b.x, b.y);
	picture2.GetDimensions(c.x, c.y);
	picture3.GetDimensions(d.x, d.y);
	return int2(k == 0 ? a : k == 1 ? b : k == 2 ? c : d);
}
// k 番目の絵を、p で読む（rgb は色×濃さ、a は濃さ）。動いているときは、この回に通った跡の中の、いちばん濃い所。t は、そこを通った時
// 色は、そこを最後に通った所の色にする。煙は、絵から離れたときの縁の色のまま流れていくため
float4 layer_at(uint k, Source s, float2 p, out float t) {
	const float2 count = float2(picture_size(k));
	const bool still = all(s.a == s.a0) && s.angle == s.angle0;
	float4 most = 0.0;
	t = 1.0;
	for (int i = 0; i <= (still ? 0 : 4); i++) {
		const float time = 1.0 - float(i) * 0.25;
		const float2 at = (rotate(p - lerp(s.a0, s.a, time), -lerp(s.angle0, s.angle, time)) / (2.0 * s.b) + 0.5) * count - 0.5;
		if (any(at < -1.0) || any(at > count)) continue;
		const int2 c = int2(floor(at));
		const float2 f = at - float2(c);
		float4 v = lerp(lerp(picture_texel(k, c), picture_texel(k, c + int2(1, 0)), f.x), lerp(picture_texel(k, c + int2(0, 1)), picture_texel(k, c + int2(1, 1)), f.x), f.y);
		v = s.radius > 0.0 ? v : float4(0.0, 0.0, 0.0, v.x);
		if (v.a <= most.a) continue;
		most = float4(most.rgb + v.rgb * ((v.a - most.a) / v.a), v.a);
		t = time;
	}
	return most;
}

// k 番目の発生源の、p での濃さ（a。内側なら1、外なら0）と、絵の色×濃さ（rgb）。ムラも入れる
// p は画面の左上からの px、spacing（px）は書き込む画像の画素の間隔
// carried は、この回の始めに出した物が、終わりまでに流される量（px）。出したそばから流れていく跡も発生源とみなす（ないと、速い流れで縞になる）
float4 source_at(uint k, Source s, float2 p, float spacing, float2 carried) {
	if (any(p < s.bounds.xy + min(carried, 0.0)) || any(p > s.bounds.zw + max(carried, 0.0))) return 0.0;
	s.a0 += carried;
	if (s.kind == kLine) s.b0 += carried;
	float4 mask;
	float t;
	if (s.kind == kLayer) {
		mask = layer_at(k, s, p, t);
	} else {
		const float2 near_at = source_distance(s, p, spacing);
		const float blur = max(s.blur, spacing), away = near_at.x;
		// 輪は線の真ん中から、画面の辺は辺の上から、薄くなり始める
		const bool from_middle = s.kind == kRing || s.kind == kEdge;
		mask = float4(0.0, 0.0, 0.0, 1.0 - (from_middle ? smoothstep(0.0, s.kind == kRing ? blur * 0.5 : blur, away) : smoothstep(-0.5 * blur, 0.5 * blur, away)));
		t = near_at.y;
	}
	if (mask.a <= 0.0 || s.noise <= 0.0) return mask;
	// ムラは発生源と一緒に動く。跡の途中では、そこを通ったときの位置から測る
	const float3 q = float3((p - lerp(s.a0, s.a, t)) * s.noise_scale, s.noise_time);
	const uint seed = uint(s.noise_seed) * 2u;
	const float n = 0.65 * smooth_noise(q, seed) + 0.35 * smooth_noise(q * float3(2.0, 2.0, 1.5) + 17.0, seed + 1u);
	return mask * (1.0 - s.noise * saturate((n - 0.5) * 1.8 + 0.5));
}

// この場所での、発生源の流速（勢いと、発生源の動き）
float2 source_push(Source s, float2 p) {
	float2 v = s.push;
	if (s.kind == kLine) v += lerp(s.move_a, s.move_b, nearest(p, s.a, s.b));
	else v += s.move_a;
	if (s.kind == kBox || s.kind == kLayer) v += s.spin * float2(s.a.y - p.y, p.x - s.a.x);
	return v;
}

// 升目の位置 p を、画面の左上からの px にする
float2 to_screen(float2 p) { return (p - origin) * cell; }

// k 番目の発生源の、升目の位置 p での濃さと色（source_at と同じ形）。出していないときは0
float4 emitted_at(uint k, float2 p, float spacing, float2 carried) {
	const Source s = sources[k];
	float4 most = 0.0;
	if (s.kind == 0 || s.active <= 0.0) return most;
	const float2 q = to_screen(p);
	const int2 shifts = low == kLoop ? 1 : 0;  // つながる端では、1画面ずらした所からも届く
	for (int y = -shifts.y; y <= shifts.y; y++)
		for (int x = -shifts.x; x <= shifts.x; x++) {
			const float4 v = source_at(k, s, q + float2(x, y) * float2(cells) * cell, spacing, carried);
			most = v.a > most.a ? v : most;
		}
	return most;
}
float mask_at(uint k, float2 p, float spacing) { return emitted_at(k, p, spacing, 0.0).a; }

#endif

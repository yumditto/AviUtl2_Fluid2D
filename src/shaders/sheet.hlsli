// 「流体化」する絵の曲がり方（流れマップ）。位置と長さは px（画面の左上から）
// 画面の位置 p にある物が、元の位置（流れていなければ、今あるはずの位置）からどれだけ離れているかを持つ。xy は、元の位置への向き
// z は、なくなった割合（押し出しの場で、新しい空気に替わった分）。w は、混ざった物が、元の位置のまわりのどれだけの範囲から来たか（散らばりの2乗。px²。縦と横のそれぞれ）
#ifndef SHEET_HLSLI
#define SHEET_HLSLI
#include "fluid.hlsli"

// core/sheet.h の Sheet と同じ並び
cbuffer Sheet : register(b4) {
	float4 carry[2];	 // この回に、絵がどれだけ動くか（元の位置との差。2行。xy が向きと大きさ、z がずらす量）
	float4 carry_back[2];  // その逆の動き
	float2 melt_way;	 // 溶けて落ちる向き
	float melt;			 // 溶けて落ちる速さ（px/秒）
	float flow_time;	 // この回の時間（秒）。流れが止まっていれば0
	float2 sheet_at;	 // 絵の真ん中
	float2 sheet_way;	 // 絵の向き（cos と sin）
	float2 sheet_half;	 // 絵の、画面での大きさの半分。0なら、画面全体に絵があるとみなす
	float drip_time;	 // 落ち方のムラの時計（秒）
	int sheet_flags;
	float sheet_spread;	 // 「広がり」で、この回に増える散らばりの2乗（px²）
	float3 unused_sheet;
};
static const int kMoving = 1, kLeap = 2;  // 絵が動いている、飛び移った

float2 apply(float4 rows[2], float2 p) { return float2(dot(rows[0].xyz, float3(p, 1.0)), dot(rows[1].xyz, float3(p, 1.0))); }

float4 cubic_weights(float f) {
	const float f2 = f * f, f3 = f2 * f;
	return float4(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}
// 範囲の外は、縁の値が続く。つながる端では、反対側へ戻る
int2 held(int2 i, int2 count) { return low == kLoop ? i - count * int2(floor(float2(i) / float2(count))) : clamp(i, 0, count - 1); }
// 画面の位置 p を、画素の数が count の画像の上の位置にする
float2 on_image(float2 p, int2 count) { return (p / cell + origin) * (float2(count) / float2(cells)) - 0.5; }

// まわりの16個を3次で混ぜる。遠く離れた所から来た物どうしが混ざるときは、その離れ方を w（散らばり）に足す
// こうすると、細かく混ざって向きだけでは表せなくなっても、絵のその範囲をならした色になり、長く流しても絵の量と色が残る
// なめらかに曲がっているだけの所では、3次の混ぜ方は2乗もそのまま通すので、散らばりは増えない
// around は、まわりの16個の散らばりの、かけ算での平均。2つの物が接する縁の線では小さく、まわり全体が混ざっている所では大きい（描くとき、縁をぼかさないため）
float4 warp_at(Texture2D<float4> image, float2 p, int2 count, out float around) {
	static const float kFar = 16.0;	 // となりの画素とこれだけ離れた所から来ていれば、つながっていない（px）
	const float2 at = on_image(p, count), f = at - floor(at);
	const int2 i = int2(floor(at));
	float4 v[4][4];
	int x, y;
	[unroll] for (y = 0; y < 4; y++)
		[unroll] for (x = 0; x < 4; x++) v[y][x] = image[held(i + int2(x, y) - 1, count)];
	const float2 base = f.y < 0.5 ? (f.x < 0.5 ? v[1][1].xy : v[1][2].xy) : (f.x < 0.5 ? v[2][1].xy : v[2][2].xy);
	// となりとつながっていない所の割合。線の上だけなら縁、あちこちなら、砂のように混ざっている
	float apart = 0.0;
	[unroll] for (y = 0; y < 4; y++)
		[unroll] for (x = 0; x < 3; x++) apart += smoothstep(0.5 * kFar, 1.5 * kFar, length(v[y][x + 1].xy - v[y][x].xy)) + smoothstep(0.5 * kFar, 1.5 * kFar, length(v[x + 1][y].xy - v[x][y].xy));
	const float sandy = smoothstep(0.3, 0.6, apart / 24.0);
	// 向きは base からの差、w は base のまわりの2乗の平均にしてから混ぜる
	float sum = 0.0, weight = 0.0;
	float4 cubic = 0.0, least = 1e30, most = -1e30;
	const float4 wx = cubic_weights(f.x), wy = cubic_weights(f.y);
	[unroll] for (y = 0; y < 4; y++)
		[unroll] for (x = 0; x < 4; x++) {
			const float2 side = 1.0 - abs(float2(x, y) - 1.0 - f) / 2.0;
			sum += side.x * side.y * log2(1.0 + v[y][x].w);
			weight += side.x * side.y;
			v[y][x].xy -= base;
			v[y][x].w += 0.5 * dot(v[y][x].xy, v[y][x].xy);
			cubic += v[y][x] * (wx[x] * wy[y]);
			if (x >= 1 && x <= 2 && y >= 1 && y <= 2) least = min(least, v[y][x]), most = max(most, v[y][x]);
		}
	around = exp2(sum / weight) - 1.0;
	// つながっていない縁では、行き過ぎないように、まわりの4つの範囲に収める
	cubic = lerp(cubic, clamp(cubic, least, most), saturate(apart));
	const float4 even = lerp(lerp(v[1][1], v[1][2], f.x), lerp(v[2][1], v[2][2], f.x), f.y);
	float4 mixed = lerp(cubic, even, sandy);
	mixed.w = max(mixed.w - 0.5 * dot(mixed.xy, mixed.xy), 0.0);
	mixed.xy += base;
	return mixed;
}
float4 warp_at(Texture2D<float4> image, float2 p, int2 count) {
	float around;
	return warp_at(image, p, count, around);
}
// まわりの4つを混ぜる（おおよそでよいとき）
float4 warp_near(Texture2D<float4> image, float2 p, int2 count) {
	const float2 at = on_image(p, count), f = at - floor(at);
	const int2 i = int2(floor(at));
	return lerp(lerp(image[held(i, count)], image[held(i + int2(1, 0), count)], f.x), lerp(image[held(i + int2(0, 1), count)], image[held(i + 1, count)], f.x), f.y);
}

#endif

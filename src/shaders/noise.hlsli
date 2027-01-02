// でたらめな数と、なめらかに変わる模様。番号と位置だけで決まる
#ifndef NOISE_HLSLI
#define NOISE_HLSLI
#include "fluid.hlsli"

uint scramble(uint3 p, uint seed) {
	uint h = p.x * 0x8da6b343u + p.y * 0xd8163841u + p.z * 0xcb1ab31fu + seed * 0x9e3779b1u;
	h = (h ^ (h >> 15)) * 0x2c1b3c6du;
	h = (h ^ (h >> 12)) * 0x297a2d39u;
	return h ^ (h >> 15);
}
// 0〜1 のでたらめな数
float random(uint3 p, uint seed) { return float(scramble(p, seed) >> 8) / 16777216.0; }

float3 fade(float3 f) { return f * f * f * (f * (f * 6.0 - 15.0) + 10.0); }

// なめらかに変わる、0〜1 のでたらめな模様
float smooth_noise(float3 p, uint seed) {
	const float3 cell_of = floor(p), f = p - cell_of;
	const float3 w = fade(f);
	const uint3 i = uint3(int3(cell_of));
	float4 v[2];
	for (uint z = 0; z < 2; z++)
		v[z] = float4(random(i + uint3(0, 0, z), seed), random(i + uint3(1, 0, z), seed), random(i + uint3(0, 1, z), seed), random(i + uint3(1, 1, z), seed));
	return lerp(blend(v[0], w.xy), blend(v[1], w.xy), w.z);
}

// 角（番号 corner）から d だけ離れた所の、でたらめな向きの坂の高さ
float slope_noise(float3 corner, float3 d, float2 repeat, uint seed) {
	corner.xy -= repeat > 0.0 ? repeat * floor(corner.xy / max(repeat, 1.0)) : 0.0;	 // つながる端では、番号を戻す
	const uint h = scramble(uint3(int3(corner)), seed);
	return dot(float3(h & 1023u, (h >> 10) & 1023u, (h >> 20) & 1023u) / 511.5 - 1.0, d);
}
// 0を中心にした、なめらかなでたらめな模様（勾配ノイズ）。値のかたまりが升目に並ばないので、差を取って流れにできる
// repeat が0でない向きは、その数だけ進むと元に戻る
float wave_noise(float3 p, float2 repeat, uint seed) {
	const float3 at = floor(p), f = p - at;
	const float3 w = fade(f);
	float2 v = 0.0;
	[unroll] for (int z = 0; z < 2; z++) {
		float4 around_v;
		[unroll] for (int k = 0; k < 4; k++) {
			const float3 side = float3(k & 1, k >> 1, z);
			around_v[k] = slope_noise(at + side, f - side, repeat, seed);
		}
		const float one = blend(around_v, w.xy);
		v = z == 0 ? float2(one, v.y) : float2(v.x, one);
	}
	return lerp(v.x, v.y, w.z);
}

// 紙の繊維に沿って広がる、縁のずれ（px）。大きいうねりと、細かいささくれ
float2 fibre_at(float2 p) {
	const float3 wide = float3(p / 22.0, 0.37), fine = float3(p / 5.0, 7.61);
	return 22.0 * float2(wave_noise(wide, 0.0, 11u), wave_noise(wide, 0.0, 12u)) + 7.0 * float2(wave_noise(fine, 0.0, 13u), wave_noise(fine, 0.0, 14u));
}

#endif

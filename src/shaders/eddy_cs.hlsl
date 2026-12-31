// 升目の角（左上）ごとに、流れの回る速さ（1/秒）と、乱流の模様を求める。force_cs が、隣との差を力にする
#include "motion.hlsli"
#include "noise.hlsli"
Texture2D<float2> velocity : register(t0);
RWTexture2D<float2> result : register(u0);

// 角のまわりの3×3を 1:2:1 で平均した、回る速さ。升目1つの細かい波まで渦とみなして強めると、煙の縁がくしの歯のようになる
// 壁と流れ出る端では、外も縁と同じ速さとみなす（回っていない）
float turning(int2 c) {
	float sum = 0.0;
	[unroll] for (int k = 0; k < 4; k++) {	// 差を取る向き。遠い2つと近い2つ
		const float sign = k < 2 ? -0.25 : 0.25;
		[unroll] for (int n = -1; n <= 1; n++) {
			const float part = sign * (n == 0 ? 0.5 : 0.25);
			const int2 i = c + int2(k - 2, n), j = c + int2(n, k - 2);
			sum += part * velocity[low == kLoop ? around(i, cells) : clamp(i, 0, cells - int2(1, 0))].y / cell.x;
			sum -= part * velocity[low == kLoop ? around(j, cells) : clamp(j, 0, cells - int2(0, 1))].x / cell.y;
		}
	}
	return sum;
}

// 乱流の加速の、流れ関数（px²/秒²）。角どうしの差を取ると、わき出しのない力になる
float stirring(float2 p) {
	static const float kPersist = 0.6;	 // 半分の大きさの模様の、力の割合
	static const float kHurry = 1.6;	 // 半分の大きさの模様の、変わる速さの割合
	const float2 q = (to_screen(p) - center) * pattern;
	float sum = 0.0, strength = stir / pattern.x, times = 1.0, hurry = 1.0;
	[unroll] for (uint k = 0; k < 5; k++) {
		const float part = saturate(detail - float(k));
		[branch] if (part > 0.0) sum += part * strength * wave_noise(float3(q * times, pattern_time * hurry), float2(repeat) * times, 1000u + seed * 8u + k);
		strength *= 0.5 * kPersist;
		times *= 2.0;
		hurry *= kHurry;
	}
	return sum;
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(int2(id.xy) > cells)) return;
	const int2 c = face(int2(id.xy));
	float2 v = 0.0;
	[branch] if (swirl > 0.0) v.x = turning(c);
	[branch] if (stir > 0.0) v.y = stirring(float2(c));
	result[id.xy] = v;
}

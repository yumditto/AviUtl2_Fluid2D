// 熱を流す（2回目、MacCormack）。冷めるのもここ
#include "heat.hlsli"
#include "motion.hlsli"
#include "solids.hlsli"
Texture2D<float2> velocity : register(t0);
Texture2D<float2> heat : register(t1);	 // 流す前
Texture2D<float2> moved : register(t2);	 // 1回目の結果
RWTexture2D<float2> result : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c >= cells)) return;
	const float2 p = float2(c) + 0.5;
	const Near near = near_solid(p);
	if (deep_inside(near)) {
		result[c] = 0.0;
		return;
	}
	float2 from, to;
	travel_both(velocity, p, dt, near, from, to);
	const float2 v = moved[c] + 0.5 * (heat[c] - blend(heat_around(moved, to)));
	const Around old = heat_around(heat, from);
	const float2 limited = clamp(v, min(min(old.a, old.b), min(old.c, old.d)), max(max(old.a, old.b), max(old.c, old.d)));
	result[c] = clamp(finite(limited) * float2(heat_keep, 1.0) * field_keep(to_screen(p), around_px(), dt), 0.0, kMaxAmount);
}

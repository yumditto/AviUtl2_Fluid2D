// 流速を流す（1回目）：流れをさかのぼった位置の値を読む
#include "solids.hlsli"
Texture2D<float2> velocity : register(t0);
RWTexture2D<float2> result : register(u0);

float carried(uint axis, float2 p) {
	const float2 from = travel(velocity, p, -dt, near_solid(p));
	return or_wind(axis, velocity_axis(velocity, axis, from), from).x;
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(int2(id.xy) > cells)) return;
	const int2 c = face(int2(id.xy));
	float2 v = 0.0;
	F2D_ONE_BY_ONE for (uint axis = 0; axis < 2; axis++) {
		if (axis == 0 ? c.y >= cells.y : c.x >= cells.x) continue;
		const float one = carried(axis, float2(c) + (axis == 0 ? float2(0.0, 0.5) : float2(0.5, 0.0)));
		v = axis == 0 ? float2(one, v.y) : float2(v.x, one);
	}
	result[id.xy] = v;
}

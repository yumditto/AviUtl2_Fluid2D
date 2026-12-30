// 流速を流す（1回目）：流れをさかのぼった位置の値を読む
#include "fluid.hlsli"
Texture2D<float2> velocity : register(t0);
RWTexture2D<float2> result : register(u0);

float carried(uint axis, float2 p) {
	const float2 from = trace(velocity, p, -dt);
	return velocity_axis(velocity, axis, from) * still_outside(from);
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(int2(id.xy) > cells)) return;
	const int2 c = face(int2(id.xy));
	const float2 p = float2(c);
	float2 v = 0.0;
	if (c.y < cells.y) v.x = carried(0, p + float2(0.0, 0.5));
	if (c.x < cells.x) v.y = carried(1, p + float2(0.5, 0.0));
	result[id.xy] = v;
}

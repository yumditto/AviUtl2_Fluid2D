// 流速を流す（1回目）：流れをさかのぼった位置の値を読む
#include "fluid.hlsli"
Texture2D<float2> velocity : register(t0);
RWTexture2D<float2> result : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c > cells)) return;
	const float2 p = float2(c);
	float2 v = 0.0;
	if (c.y < cells.y) v.x = velocity_axis(velocity, 0, trace(velocity, p + float2(0.0, 0.5), -dt));
	if (c.x < cells.x) v.y = velocity_axis(velocity, 1, trace(velocity, p + float2(0.5, 0.0), -dt));
	result[c] = v;
}

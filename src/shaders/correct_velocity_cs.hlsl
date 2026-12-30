// 流速を流す（2回目、MacCormack）：1回目の結果を逆に流して元と比べ、ずれの半分を直す。まわりの4つの値は超えさせない
#include "fluid.hlsli"
Texture2D<float2> velocity : register(t0);	// 流す前
Texture2D<float2> moved : register(t1);		// 1回目の結果
RWTexture2D<float2> result : register(u0);

float corrected(uint axis, int2 c, float2 p) {
	const float back = velocity_axis(moved, axis, trace(velocity, p, dt));
	const float v = moved[c][axis] + 0.5 * (velocity[c][axis] - back);
	float2 f;
	const float2 from = trace(velocity, p, -dt);
	const float4 near = velocity_around(velocity, axis, from, f) * still_outside(from);
	return clamp(v, min(min(near.x, near.y), min(near.z, near.w)), max(max(near.x, near.y), max(near.z, near.w)));
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(int2(id.xy) > cells)) return;
	const int2 c = face(int2(id.xy));
	const float2 p = float2(c);
	float2 v = 0.0;
	if (c.y < cells.y) v.x = corrected(0, c, p + float2(0.0, 0.5));
	if (c.x < cells.x) v.y = corrected(1, c, p + float2(0.5, 0.0));
	result[id.xy] = stop_at_walls(c, clamp(finite(v), -kMaxSpeed, kMaxSpeed));
}

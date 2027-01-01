// 流速を流す（2回目、MacCormack）：1回目の結果を逆に流して元と比べ、ずれの半分を直す。まわりの4つの値は超えさせない。止まるのもここ
#include "solids.hlsli"
Texture2D<float2> velocity : register(t0);	// 流す前
Texture2D<float2> moved : register(t1);		// 1回目の結果
RWTexture2D<float2> result : register(u0);

float corrected(uint axis, int2 c, float2 p) {
	float2 f, from, to;
	travel_both(velocity, p, dt, near_solid(p), from, to);
	const float v = moved[c][axis] + 0.5 * (velocity[c][axis] - velocity_axis(moved, axis, to));
	const float4 near = or_wind(axis, velocity_around(velocity, axis, from, f), from);
	return clamp(v, min(min(near.x, near.y), min(near.z, near.w)), max(max(near.x, near.y), max(near.z, near.w)));
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(int2(id.xy) > cells)) return;
	const int2 c = face(int2(id.xy));
#ifdef F2D_SOLID
	// 障害物の奥は、障害物と一緒に動く。障害物が動いて空いた所の、始めの流速になる
	if (deep_inside(near_solid(float2(c) + 0.5))) {
		result[id.xy] = stop_at_walls(c, clamp(finite(solid_at_faces(c)), -kMaxSpeed, kMaxSpeed));
		return;
	}
#endif
	float2 v = 0.0;
	F2D_ONE_BY_ONE for (uint axis = 0; axis < 2; axis++) {
		if (axis == 0 ? c.y >= cells.y : c.x >= cells.x) continue;
		const float one = corrected(axis, c, float2(c) + (axis == 0 ? float2(0.0, 0.5) : float2(0.5, 0.0)));
		v = axis == 0 ? float2(one, v.y) : float2(v.x, one);
	}
	v = wind + (v - wind) * flow_keep;
	result[id.xy] = stop_at_walls(c, clamp(finite(v), -kMaxSpeed, kMaxSpeed));
}

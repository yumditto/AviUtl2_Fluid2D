// 流速を流す（「高品質」）：流れをさかのぼった位置の値を、3次で読む。まわりの4つの値は超えさせない。止まるのもここ
#include "solids.hlsli"
Texture2D<float2> flow : register(t0);		// 流れ
Texture2D<float2> velocity : register(t1);	// 流す流速（1組の2回目では、流れと違う）
RWTexture2D<float2> result : register(u0);

// 3次補間（Catmull-Rom）の重み
float4 weights(float x) {
	const float x2 = x * x, x3 = x2 * x;
	return float4(-0.5 * x3 + x2 - 0.5 * x, 1.5 * x3 - 2.5 * x2 + 1.0, -1.5 * x3 + 2.0 * x2 + 0.5 * x, 0.5 * x3 - 0.5 * x2);
}
// 位置 p の流速（axis の向き）。端の扱いは velocity_around と同じ
float read_fine(uint axis, float2 p) {
	const int2 last = cells - int2(axis == 0 ? 0 : 1, axis == 0 ? 1 : 0);
	p -= axis == 0 ? float2(0.0, 0.5) : float2(0.5, 0.0);
	p = low == kLoop ? p : clamp(p, 0.0, float2(last));
	const int2 i = low == kLoop ? int2(floor(p)) : min(int2(p), last - 1);
	const float2 f = p - float2(i);
	const float4 wx = weights(f.x), wy = weights(f.y);
	float sum = 0.0, least = 1e9, most = -1e9;
	[loop] for (int n = 0; n < 4; n++) {
		float4 row = 0.0;  // 横に並ぶ4つ
		[unroll] for (int x = 0; x < 4; x++) {
			const int2 c = i + int2(x, n) - 1;
			row[x] = velocity[low == kLoop ? around(c, cells) : clamp(c, 0, last)][axis];
		}
		sum += dot(row, wx) * dot(wy, n == int4(0, 1, 2, 3));
		if (n == 1 || n == 2) {
			least = min(least, min(row.y, row.z));
			most = max(most, max(row.y, row.z));
		}
	}
	return clamp(sum, least, most);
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
		const float2 p = float2(c) + (axis == 0 ? float2(0.0, 0.5) : float2(0.5, 0.0)), from = travel(flow, p, -dt, near_solid(p));
		const float one = or_wind(axis, read_fine(axis, from), from).x;
		v = axis == 0 ? float2(one, v.y) : float2(v.x, one);
	}
	v = wind + (v - wind) * flow_keep;
	result[id.xy] = stop_at_walls(c, clamp(finite(v), -kMaxSpeed, kMaxSpeed));
}

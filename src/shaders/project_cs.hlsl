// 圧力の差を流速から引く。これで、わき出しも吸い込みもない流れになる
#include "solids.hlsli"
Texture2D<float2> velocity : register(t0);
Texture2D<float> pressure : register(t1);
RWTexture2D<float2> result : register(u0);

// 流れ出る端では、辺の上で圧力が0。外側の升目には、内側の逆の値があるとみなす。壁の外は、内側と同じ値
float pressure_at(int2 c) {
	c = around(c, cells);
	const int2 near = clamp(c, 0, cells - 1);
	const bool open = any((c < 0 && low == kOpen) || (c >= cells && high == kOpen));
	return open ? -pressure[near] : pressure[near];
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(int2(id.xy) > cells)) return;
	const int2 c = face(int2(id.xy));
	float2 v = velocity[c];
	const float here = pressure_at(c);
	if (c.y < cells.y) v.x -= (here - pressure_at(c - int2(1, 0))) * slope.x;
	if (c.x < cells.x) v.y -= (here - pressure_at(c - int2(0, 1))) * slope.y;
#ifdef F2D_SOLID
	const float2 a = open[c];
	if (any(a <= 0.0)) {  // ふさがった辺は、障害物と一緒に動く
		const float2 own = solid_at_faces(c);
		v = a > 0.0 ? v : own;
	}
#endif
	result[id.xy] = v;
}

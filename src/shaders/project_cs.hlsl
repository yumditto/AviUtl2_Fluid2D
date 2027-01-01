// 圧力の差を流速から引く。これで、わき出しも吸い込みもない流れになる
#include "solids.hlsli"
Texture2D<float2> velocity : register(t0);
Texture2D<float> pressure : register(t1);
RWTexture2D<float2> result : register(u0);
#ifdef F2D_FINE
RWTexture2D<float2> turned : register(u1);	// 圧力が変えた分を、2倍にして引いた流速
#endif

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
	const float2 before = velocity[c];
	float2 v = before, twice;
	const float here = pressure_at(c);
	if (c.y < cells.y) v.x -= (here - pressure_at(c - int2(1, 0))) * slope.x;
	if (c.x < cells.x) v.y -= (here - pressure_at(c - int2(0, 1))) * slope.y;
	twice = 2.0 * v - before;
#ifdef F2D_SOLID
	const float2 a = open[c];
	if (any(a <= 0.0)) {  // ふさがった辺は、障害物と一緒に動く
		const float2 own = solid_at_faces(c);
		v = a > 0.0 ? v : own;
		twice = a > 0.0 ? twice : own;
	}
#ifdef F2D_FINE
	// 障害物の縁から升目4つまでの所では、2倍に引くのを弱める。角の狭い辺の流れまで2倍に直して、速くなりすぎるため
	twice = lerp(v, twice, saturate((solid_nearest(to_screen(float2(c))) / size - 1.0) / 3.0));
#endif
#endif
	result[id.xy] = v;
#ifdef F2D_FINE
	turned[id.xy] = twice;
#endif
}

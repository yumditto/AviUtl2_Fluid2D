// 圧力の差を流速から引く。これで、わき出しも吸い込みもない流れになる
#include "fluid.hlsli"
Texture2D<float2> velocity : register(t0);
Texture2D<float> pressure : register(t1);
RWTexture2D<float2> result : register(u0);

// 画面の端（流れ出る）では、辺の上で圧力が0。外側の升目には、内側の逆の値があるとみなす
float pressure_at(int2 c) {
	const int2 inside = clamp(c, 0, cells - 1);
	return any(c != inside) ? -pressure[inside] : pressure[c];
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c > cells)) return;
	float2 v = velocity[c];
	const float here = pressure_at(c);
	if (c.y < cells.y) v.x -= here - pressure_at(c - int2(1, 0));
	if (c.x < cells.x) v.y -= here - pressure_at(c - int2(0, 1));
	result[c] = v;
}

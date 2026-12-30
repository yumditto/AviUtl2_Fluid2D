// 升目ごとの、出ていく量と入る量の差（圧力の式の右辺）。発生源の「放射」の分だけ、膨らむようにする
#include "sources.hlsli"
Texture2D<float2> velocity : register(t0);
RWTexture2D<float> result : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c >= cells)) return;
	const float2 v = velocity[c];
	float sum = (velocity[c + int2(1, 0)].x - v.x) * slope.x + (velocity[c + int2(0, 1)].y - v.y) * slope.y;
	for (uint k = 0; k < 4; k++)
		if (sources[k].expand != 0.0) sum -= sources[k].expand * mask_at(k, float2(c) + 0.5, size) * size;
	result[c] = sum;
}

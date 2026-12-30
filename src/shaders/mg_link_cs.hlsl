// 障害物があるとき、粗い段の辺の通りやすさを、細かい段の辺2つから求める
#include "mg_cross.hlsli"
RWTexture2D<float4> across_result : register(u0);
RWTexture2D<float4> down_result : register(u1);

float4 link(int2 face, int2 step) {
	float4 sum = 0.0;
	[unroll] for (int i = 0; i < 2; i++) {
		const Crossing r = cross_at(face + (step.x ? int2(0, i) : int2(i, 0)), step);
		sum += float4(dot(r.ease, r.from == 0 && r.to == 0), dot(r.ease, r.from == 0 && r.to == 1), dot(r.ease, r.from == 1 && r.to == 0), dot(r.ease, r.from == 1 && r.to == 1));
	}
	return sum;
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy) * 2;	 // size は細かい段の大きさ
	if (any(c > size)) return;
	if (c.y < size.y) across_result[id.xy] = link(c, int2(1, 0));
	if (c.x < size.x) down_result[id.xy] = link(c, int2(0, 1));
}

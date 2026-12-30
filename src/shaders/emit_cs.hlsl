// 発生源の熱を足す（今の熱より高いときだけ、その値にする。分割数を変えても濃さが変わらない）
#include "sources.hlsli"
Texture2D<float2> heat : register(t0);
RWTexture2D<float2> result : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c >= cells)) return;
	float2 h = heat[c];
	for (uint k = 0; k < 4; k++) h.x = max(h.x, sources[k].heat * mask_at(k, float2(c) + 0.5, size));
	result[c] = h;
}

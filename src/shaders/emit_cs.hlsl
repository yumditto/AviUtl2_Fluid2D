// 発生源の熱を足す（今の熱より高いときだけ、その値にする。分割数を変えても濃さが変わらない）
#include "sources.hlsli"
Texture2D<float2> heat : register(t0);
Texture2D<float2> velocity : register(t1);
RWTexture2D<float2> result : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c >= cells)) return;
	float2 h = heat[c];
	// 前の回の間に、流れながら受け取った熱も足す（受け取ってから今までに冷めた分は引く）
	// 今の位置だけで足すと、回ごとに熱の縞ができ、風や速い流れの中で煙の縁がくしの歯のようになる
	static const int kParts = 4;
	const float2 p = float2(c) + 0.5, way = velocity_at(velocity, p) * dt / cell;
	for (int n = 0; n <= kParts; n++) {
		const float part = float(n) / float(kParts), left = pow(max(heat_keep, 0.0), part);
		for (uint k = 0; k < 4; k++) h.x = max(h.x, left * sources[k].heat * mask_at(k, p - way * part, size));
	}
	result[c] = h;
}

// 残りを求め、4つずつ足して粗い段の右辺にする
#include "multigrid.hlsli"
Texture2D<float> right : register(t0);
Texture2D<float> pressure : register(t1);
RWTexture2D<float> coarse : register(u0);

float residual(int2 c) {
	const float sum = pressure[c - int2(1, 0)] + pressure[c + int2(1, 0)] + pressure[c - int2(0, 1)] + pressure[c + int2(0, 1)];
	return right[c] - (sum - weight(c) * pressure[c]);
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy) * 2;	 // size は細かい段の大きさ
	if (any(c >= size)) return;
	coarse[id.xy] = residual(c) + residual(c + int2(1, 0)) + residual(c + int2(0, 1)) + residual(c + int2(1, 1));
}

// 市松模様の片方の升目を、まわりの値から直す
#include "multigrid.hlsli"
Texture2D<float> right : register(t0);
RWTexture2D<float> pressure : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.x * 2 + ((id.y + color) & 1), id.y);
	if (any(c >= size)) return;
	// 範囲の外を読むと0（Direct3D の決まり）
	const float sum = pressure[c - int2(1, 0)] + pressure[c + int2(1, 0)] + pressure[c - int2(0, 1)] + pressure[c + int2(0, 1)];
	pressure[c] = (sum - right[c]) / weight(c);
}

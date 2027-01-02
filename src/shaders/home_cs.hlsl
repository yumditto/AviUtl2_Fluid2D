// 絵の曲がり方（sheet.hlsli）から、画面の画素の角ごとに、そこにある物の元の位置（px）となくなった割合、散らばりを求める。画像は、画面より縦横1つ多い
#include "sheet.hlsli"
Texture2D<float4> warp : register(t1);
RWTexture2D<float4> result : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	uint2 count;
	warp.GetDimensions(count.x, count.y);
	const float2 p = float2(id.xy);
	float around;
	float4 v = warp_at(warp, p, int2(count), around);
	v.w = around;
	result[id.xy] = finite(float4(p, 0.0, 0.0) + v);
}

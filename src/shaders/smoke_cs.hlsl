// 煙の量から絵を作る。流れは計算し直さない
#include "fluid.hlsli"
cbuffer Smoke : register(b2) {
	float4 colors[4];  // 発生源1〜4の色（1を超えてもよい）
	uint2 screen;	   // 画面の大きさ
	float density;	   // 濃さ（1 = 100%）
	float unused_smoke;
};
Texture2D<float4> smoke : register(t0);
RWTexture2D<float4> target : register(u0);

static const float kThickness = 3.0;  // 煙の量1・濃さ100%で、後ろを95%隠す

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= screen)) return;
	// 煙の画像と画面の画素がそろっているときは、混ざらずにそのまま読まれる
	const float2 at = (float2(id.xy) + 0.5 + origin * cell) / texel - 0.5;
	uint2 count;
	smoke.GetDimensions(count.x, count.y);
	const float2 f = at - floor(at);
	const int2 i = border(int2(floor(at)), int2(count)), j = border(int2(floor(at)) + 1, int2(count));
	const float4 amount = lerp(lerp(smoke[i], smoke[int2(j.x, i.y)], f.x), lerp(smoke[int2(i.x, j.y)], smoke[j], f.x), f.y);
	const float total = dot(amount, 1.0);
	const float alpha = 1.0 - exp(-kThickness * density * total);
	const float3 color = (colors[0].rgb * amount.x + colors[1].rgb * amount.y + colors[2].rgb * amount.z + colors[3].rgb * amount.w) / max(total, 1e-6);
	target[id.xy] = float4(color * alpha, alpha);  // 乗算済みアルファ
}

// 煙の量から絵を作る。流れは計算し直さない
#include "solids.hlsli"
cbuffer Smoke : register(b2) {
	float4 colors[4];  // 発生源1〜4の色（1を超えてもよい）。絵の色を使う発生源は0（tint に入っている）
	uint2 screen;	   // 画面の大きさ
	float density;	   // 濃さ（1 = 100%）
	float unused_smoke;
};
Texture2D<float4> smoke : register(t0);
Texture2D<float4> tint : register(t1);	// 絵の色を使う発生源の、色×量の合計。ないときは0が読まれる
RWTexture2D<float4> target : register(u0);

static const float kThickness = 3.0;  // 煙の量1・濃さ100%で、後ろを95%隠す

float4 read(Texture2D<float4> image, int2 i, int2 j, float2 f) { return lerp(lerp(image[i], image[int2(j.x, i.y)], f.x), lerp(image[int2(i.x, j.y)], image[j], f.x), f.y); }

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= screen)) return;
	// 煙の画像と画面の画素がそろっているときは、混ざらずにそのまま読まれる
	const float2 at = (float2(id.xy) + 0.5 + origin * cell) / texel - 0.5;
	uint2 count;
	smoke.GetDimensions(count.x, count.y);
	const float2 f = at - floor(at);
	const int2 i = border(int2(floor(at)), int2(count)), j = border(int2(floor(at)) + 1, int2(count));
	const float4 amount = read(smoke, i, j, f);
	const float total = dot(amount, 1.0);
	float alpha = 1.0 - exp(-kThickness * density * total);
#ifdef F2D_SOLID
	alpha *= saturate(solid_nearest(float2(id.xy) + 0.5) + 0.5);  // 障害物の形に切り抜く
#endif
	const float3 color = (colors[0].rgb * amount.x + colors[1].rgb * amount.y + colors[2].rgb * amount.z + colors[3].rgb * amount.w + read(tint, i, j, f).rgb) / max(total, 1e-6);
	target[id.xy] = float4(color * alpha, alpha);  // 乗算済みアルファ
}

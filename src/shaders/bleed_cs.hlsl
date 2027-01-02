// 「流体化」した絵を、紙に染みたようににじませる。元の位置から離れた所ほど、広くにじむ
#include "noise.hlsli"
cbuffer Bleed : register(b2) {
	uint2 screen;  // 画面の大きさ
	float bleed;   // にじみ（1 = 100%）
	float keep;	   // 流れの残り方（1 − 復元度）
};
Texture2D<float4> drawn : register(t0);	 // sheet_cs の絵
Texture2D<float4> home : register(t1);	 // home_cs の結果
Texture2D<float4> small : register(t2);	 // 半分ずつ縮めた drawn
RWTexture2D<float4> target : register(u0);

static const float kFar = 120.0;	 // いちばんにじむ所までの、元の位置からの離れ方（px）
static const float kSpread = 14.0;	 // にじみ100%の、そこでの標準偏差（px）

// count は、段 level の画素の数。画素ごとに段が違うので、GetDimensions には聞かない（となりの画素の段の答えが返るGPUがあった）
float4 read(Texture2D<float4> image, float2 p, int level, int2 count) {
	const float2 at = p * (float2(count) / float2(screen)) - 0.5, f = at - floor(at);
	const int2 i = int2(floor(at)), last = count - 1;
	// なめらかに混ぜる重み（3次のBスプライン）
	const float2 g = 1.0 - f;
	const float2 w[4] = { g * g * g / 6.0, (3.0 * f * f * (f - 2.0) + 4.0) / 6.0, (3.0 * g * g * (g - 2.0) + 4.0) / 6.0, f * f * f / 6.0 };
	float4 sum = 0.0;
	[loop] for (uint n = 0; n < 16; n++) sum += image.Load(int3(clamp(i + int2(n & 3, n >> 2) - 1, 0, last), level)) * (w[n & 3].x * w[n >> 2].y);
	return sum;
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= screen)) return;
	const int2 c = int2(id.xy);
	const float2 p = float2(c) + 0.5;
	// 元の位置からの離れ方。ちがう所から来た物が接する線で、にじみが途切れないように、まわりの何か所かの平均にする
	float far = 0.0;
	[unroll] for (int k = 0; k < 9; k++) {
		const int2 i = clamp(c + 5 * (int2(k % 3, k / 3) - 1), 0, int2(screen));
		far += length(home[i].xy - float2(i)) / 9.0;
	}
	const float amount = bleed * saturate(far * keep / kFar);
	float4 color = drawn[c];
	[branch] if (amount > 0.0) {
		uint2 count;
		uint levels;
		small.GetDimensions(0, count.x, count.y, levels);
		const float2 q = p + amount * fibre_at(p);
		// 縮めた絵の段 n は、標準偏差が画素の大きさ（2px から）の0.65倍のぼかしになる
		const float wide = amount * kSpread / 1.3, level = clamp(log2(max(wide, 1.0)), 0.0, float(levels) - 1.0);
		const int first = int(level), second = min(first + 1, int(levels) - 1);
		color = lerp(read(small, q, first, max(int2(count) >> first, 1)), read(small, q, second, max(int2(count) >> second, 1)), frac(level));
		[branch] if (wide < 1.0) color = lerp(read(drawn, q, 0, int2(screen)), color, wide);
		color = lerp(drawn[c], color, saturate(8.0 * amount));  // 流れ始めの所で、急にぼけない
	}
	target[c] = finite(color);
}

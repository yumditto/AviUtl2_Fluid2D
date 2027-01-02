// 煙の量から絵を作る所で、煙・インク・絵の具に共通の物
#ifndef PAINTING_HLSLI
#define PAINTING_HLSLI
#include "smoke.hlsli"
#include "solids.hlsli"
cbuffer Smoke : register(b2) {
	float4 colors[4];	  // 発生源1〜4の色（1を超えてもよい）。絵の色を使う発生源は0で、w が1（色は tint に入っている）
	float4 gradient[8];	  // グラデーションの色と、位置（w、0〜1）
	float3 shadow_color;
	float gradient_width;
	float3 light_color;	  // 強さも掛けた物
	float density;		  // 濃さ（1 = 100%）
	uint2 screen;		  // 画面の大きさ
	float2 light_way;	  // ライトのある向き
	int coloring;		  // 塗り方：0=発生源の色、1=濃さ、2=温度、3=速さ
	int stops;			  // gradient の、使う数
	float contrast;		  // 1 = 100%
	float softness;		  // 縁の柔らかさ（0.5 なら、煙の量のまま）
	float shadow;		  // 影の濃さ（1 = 100%）
	float relief;		  // 立体感（1 = 100%）
	float exposure;
	float soft_level;	  // 縁を柔らかくするとき読む、soft の段。マイナスは、もとの煙から混ぜていく
	float absorb;		  // ここから下は、インクと絵の具だけ：吸収（1 = 100%）
	float bleed;		  // にじみ（1 = 100%）
	float pool;			  // 縁のたまり（1 = 100%）
	float pool_level;	  // 縁を探すとき読む、soft の段。数え方は soft_level と同じ
};
Texture2D<float4> smoke : register(t0);
Texture2D<float4> tint : register(t1);	// 絵の色を使う発生源の、色×量の合計。ないときは0が読まれる
Texture2D<float4> soft : register(t4);	// 半分ずつ縮めた smoke と tint
Texture2D<float4> soft_tint : register(t5);
Texture2D<float4> light : register(t6);	 // light_cs の結果
Texture2D<float2> field : register(t7);	 // 温度か流速（塗り方で使う物）
RWTexture2D<float4> target : register(u0);

float4 read(Texture2D<float4> image, int2 i, int2 j, float2 f) { return lerp(lerp(image[i], image[int2(j.x, i.y)], f.x), lerp(image[int2(i.x, j.y)], image[j], f.x), f.y); }
// 画面の位置 p の煙の量
float4 smoke_at(Texture2D<float4> image, float2 p) {
	uint2 count;
	smoke.GetDimensions(count.x, count.y);
	// 煙の画像と画面の画素がそろっているときは、混ざらずにそのまま読まれる
	const float2 at = (p + origin * cell) / texel - 0.5, f = at - floor(at);
	return read(image, border(int2(floor(at)), int2(count)), border(int2(floor(at)) + 1, int2(count)), f);
}
// 段 level（小数でもよい）の縮めた絵を、なめらかに読む。sharp は、その位置の、もとの煙
float4 blurred(Texture2D<float4> image, float2 p, float4 sharp, float level) {
	const int first = int(max(level, 0.0));
	const float4 near_one = soft_at(image, p, first);
	return level < 0.0 ? lerp(near_one, sharp, -level) : lerp(near_one, soft_at(image, p, first + 1), frac(level));
}

float3 gradient_at(float v) {
	float3 color = gradient[0].rgb;
	[loop] for (int i = 1; i < stops; i++) color = lerp(color, gradient[i].rgb, saturate((v - gradient[i - 1].w) / max(gradient[i].w - gradient[i - 1].w, 1e-4)));
	return color;
}
// 塗り方に使う値。発生源の中の濃さと温度、800px/秒の速さが1
float value_at(float2 p, float total) {
	if (coloring == 1) return total;
	const float2 at = p / cell + origin;
	if (coloring == 3) return length(velocity_at(field, at)) / 800.0;
	const float2 q = clamp(at - 0.5, -2.0, float2(cells) + 1.0), f = q - floor(q);
	const int2 i = border(int2(floor(q)), cells), j = border(int2(floor(q)) + 1, cells);
	return blend(float4(field[i].x, field[int2(j.x, i.y)].x, field[int2(i.x, j.y)].x, field[j].x), f);
}
// 煙の量の、後ろを隠す割合
float cover_of(float4 amount) { return 1.0 - exp(-thickness(dot(amount, 1.0), density, contrast)); }
// 発生源の色を、量に応じて足し合わせる
float3 mixed_light(float4 amount, float3 tinted) {
	return (colors[0].rgb * amount.x + colors[1].rgb * amount.y + colors[2].rgb * amount.z + colors[3].rgb * amount.w + tinted) / max(dot(amount, 1.0), 1e-6);
}
// 障害物の形に切り抜く
float cut_at(float2 p) {
#ifdef F2D_SOLID
	return saturate(solid_nearest(p) + 0.5);
#else
	return 1.0;
#endif
}

#endif

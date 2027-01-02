// 煙の量から絵を作る。流れは計算し直さない
#include "smoke.hlsli"
#include "solids.hlsli"
cbuffer Smoke : register(b2) {
	float4 colors[4];	  // 発生源1〜4の色（1を超えてもよい）。絵の色を使う発生源は0（tint に入っている）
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
float4 blurred(Texture2D<float4> image, float2 p, float4 sharp) {
	const int level = int(max(soft_level, 0.0));
	const float4 near_one = soft_at(image, p, level);
	return soft_level < 0.0 ? lerp(near_one, sharp, -soft_level) : lerp(near_one, soft_at(image, p, level + 1), frac(soft_level));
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

float height_at(float2 p) { return log2(1.0 + thickness(dot(smoke_at(smoke, p), 1.0), density, contrast)); }
// 煙に当たる光の色。alpha は、その所の煙の濃さ
float3 light_at(float2 p, float alpha) {
	const float4 v = soft_at(light, p, 0);
	// 光は中で何度も向きを変えて、少し回り込む
	const float through = lerp(exp(-v.x), exp(-0.25 * v.x), 0.3);
	// 細かいふくらみは、煙をそのまま見て足す
	static const float kNear = 2.0;
	const float2 x = float2(kNear, 0.0), y = float2(0.0, kNear);
	const float2 slope = v.zw + float2(height_at(p + x) - height_at(p - x), height_at(p + y) - height_at(p - y)) * (0.5 / (2.0 * kNear) * saturate(2.0 - 2.0 * softness));
	const float3 up = normalize(float3(-9.0 * slope, 1.0)), to_light = normalize(float3(light_way, 0.75));
	static const float kWrap = 0.3;	 // 裏側にも、少し光が回り込む
	const float facing = max(dot(up, to_light) + kWrap, 0.0) / (to_light.z + kWrap);  // 平らな所が1
	// 薄い煙は向こうが透けて、ふくらんで見えないので、立体感を弱める
	const float lit = saturate((1.0 - shadow * (1.0 - through)) * lerp(1.0, facing, relief * alpha));
	return shadow_color + max(light_color - shadow_color, 0.0) * lit;
}

// 煙の量の、後ろを隠す割合
float cover_of(float4 amount) { return 1.0 - exp(-thickness(dot(amount, 1.0), density, contrast)); }
// 薄い縁を切り落として、はっきりした縁にする。縁が階段にならないように、画素の中の4か所で見て平均する
float crisp_cover(float2 p) {
	const float crisp = 1.0 - 2.0 * softness;
	float sum = 0.0;
	[loop] for (int k = 0; k < 4; k++) {
		const float2 o = (float2(k & 1, k >> 1) - 0.5) * saturate(4.0 * crisp);
		const float v = saturate((cover_of(smoke_at(smoke, p + 0.5 * o + 0.25 * float2(-o.y, o.x))) - 0.4 * crisp) / (1.0 - 0.8 * crisp));
		sum += 0.25 * lerp(v, v * v * (3.0 - 2.0 * v), crisp);
	}
	return sum;
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= screen)) return;
	const float2 p = float2(id.xy) + 0.5;
	float4 amount = smoke_at(smoke, p), tinted = smoke_at(tint, p);
	[branch] if (softness > 0.5) {
		amount = blurred(soft, p, amount);
		tinted = blurred(soft_tint, p, tinted);
	}
	const float total = dot(amount, 1.0);
	float alpha = cover_of(amount);
	[branch] if (softness < 0.5) alpha = crisp_cover(p);
#ifdef F2D_SOLID
	alpha *= saturate(solid_nearest(p) + 0.5);	// 障害物の形に切り抜く
#endif
	float3 color = (colors[0].rgb * amount.x + colors[1].rgb * amount.y + colors[2].rgb * amount.z + colors[3].rgb * amount.w + tinted.rgb) / max(total, 1e-6);
	[branch] if (coloring != 0) color = gradient_at(value_at(p, total) / gradient_width);
	[branch] if (alpha > 0.0) color *= light_at(p, alpha);
	target[id.xy] = finite(float4(color * (alpha * exposure), alpha));	// 乗算済みアルファ
}

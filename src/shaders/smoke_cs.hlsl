// 煙の量から絵を作る。流れは計算し直さない
#include "painting.hlsli"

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
		amount = blurred(soft, p, amount, soft_level);
		tinted = blurred(soft_tint, p, tinted, soft_level);
	}
	const float total = dot(amount, 1.0);
	float alpha = cover_of(amount);
	[branch] if (softness < 0.5) alpha = crisp_cover(p);
	alpha *= cut_at(p);
	float3 color = mixed_light(amount, tinted.rgb);
	[branch] if (coloring != 0) color = gradient_at(value_at(p, total) / gradient_width);
	[branch] if (alpha > 0.0) color *= light_at(p, alpha);
	target[id.xy] = finite(float4(color * (alpha * exposure), alpha));	// 乗算済みアルファ
}

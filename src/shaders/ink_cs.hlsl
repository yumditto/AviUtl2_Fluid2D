// 煙の量から、インクの絵を作る。F2D_PAINT を付けると絵の具。流れは計算し直さない
#include "painting.hlsli"
#include "noise.hlsli"
#ifdef F2D_PAINT
#include "pigment.hlsli"
#endif

// 光を通すほど濃くなるインクの色。混ざった所は、それぞれの色を通った光になる（青と黄なら緑）
float3 ink_color(float4 amount, float3 tinted, float thick) {
	static const float kLeast = 0.004, kMost = 0.94;  // 白や原色でも、重なると少しずつ濃くなるように、端を止める
	float3 sum = 0.0;
	float from_picture = 0.0;
	[unroll] for (int k = 0; k < 4; k++) {
		sum += log(clamp(colors[k].rgb, kLeast, kMost)) * (amount[k] * (1.0 - colors[k].w));
		from_picture += amount[k] * colors[k].w;
	}
	sum += log(clamp(tinted / max(from_picture, 1e-6), kLeast, kMost)) * from_picture;
	return exp(sum / max(dot(amount, 1.0), 1e-6) * (absorb * (0.5 + 0.25 * thick)));
}

#ifdef F2D_PAINT
float3 paint_color(float4 amount, float3 tinted, float deep) {
	Pigment sum = (Pigment)0;
	float from_picture = 0.0;
	[unroll] for (int k = 0; k < 4; k++) {
		add_pigment(sum, colors[k].rgb, amount[k] * (1.0 - colors[k].w));
		from_picture += amount[k] * colors[k].w;
	}
	add_pigment(sum, tinted / max(from_picture, 1e-6), from_picture);
	return color_of(sum, deep);
}
#endif

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= screen)) return;
	const float2 here = float2(id.xy) + 0.5;
	float2 p = here;
	[branch] if (bleed > 0.0) p += bleed * fibre_at(here);
	float4 amount = smoke_at(smoke, p), tinted = smoke_at(tint, p);
	const float4 sharp = amount;
	[branch] if (bleed > 0.0) {
		amount = blurred(soft, p, amount, soft_level);
		tinted = blurred(soft_tint, p, tinted, soft_level);
	}
	// 縁のすぐ内側に、色がたまる。まわりをならした濃さより濃い所が、内側
	float gathered = 0.0;
	[branch] if (pool > 0.0) gathered = pool * saturate(2.5 * (cover_of(amount) - cover_of(blurred(soft, p, sharp, pool_level))));
	const float total = dot(amount, 1.0);
	const float thick = thickness(total, density, contrast) * (1.0 + 3.0 * gathered);
	float3 color;
#ifdef F2D_PAINT
	const float alpha = (1.0 - exp(-2.5 * thick)) * cut_at(here);	// 絵の具は、薄くても下を隠す
	const float deep = absorb * (1.0 + 3.0 * gathered);
	[branch] if (coloring == 0) color = paint_color(amount, tinted.rgb, deep);
	else {
		Pigment one = (Pigment)0;
		add_pigment(one, gradient_at(value_at(p, total) / gradient_width), 1.0);
		color = color_of(one, deep);
	}
#else
	const float alpha = (1.0 - exp(-thick)) * cut_at(here);
	[branch] if (coloring == 0) color = ink_color(amount, tinted.rgb, thick);
	else color = pow(clamp(gradient_at(value_at(p, total) / gradient_width), 0.004, 0.94), absorb * (0.5 + 0.25 * thick));
#endif
	target[id.xy] = finite(float4(color * (alpha * exposure), alpha));	// 乗算済みアルファ
}

// 確認表示。画面の1画素ごとに、流速・圧力・温度・発生源を色にする
#include "heat.hlsli"
#include "sources.hlsli"
#include "solids.hlsli"
cbuffer View : register(b2) {
	float4 colors[4];  // 発生源1〜4の色
	uint2 screen;	   // 画面の大きさ
	uint kind;		   // 0=流速、1=圧力、2=温度、3=発生源、4=障害物
	uint unused_view;
};
Texture2D<float2> velocity : register(t0);
Texture2D<float2> heat : register(t1);
Texture2D<float> pressure : register(t2);
RWTexture2D<float4> target : register(u0);

// 0〜∞ を 0〜1 にする。half で半分の明るさ
float soft(float v, float middle) { return v / (v + middle); }

// 向きが色、速さが明るさ（右=赤、下=黄緑、左=水色、上=紫）
float3 velocity_color(float2 v) {
	const float speed = length(v);
	if (speed < 1e-4) return 0.0;
	const float hue = atan2(v.y, v.x) / 6.2831853;
	const float3 color = saturate(abs(frac(hue + float3(0.0, 2.0 / 3.0, 1.0 / 3.0)) * 6.0 - 3.0) - 1.0);
	return lerp(1.0, color, 0.75) * sqrt(soft(speed, 150.0));
}

// 押している所が赤、引いている所が青
float3 pressure_color(float2 p) {
	p -= 0.5;
	const int2 i = border(int2(floor(p)), cells), j = border(int2(floor(p)) + 1, cells);
	const float v = blend(float4(pressure[i], pressure[int2(j.x, i.y)], pressure[int2(i.x, j.y)], pressure[j]), p - floor(p));
	const float strength = soft(abs(v) * size / dt, 10000.0);	 // 升目の大きさと時間の刻みによらない値（px²/秒²）
	return strength * (v > 0.0 ? float3(1.0, 0.25, 0.1) : float3(0.1, 0.4, 1.0));
}

// 黒 → 赤 → 黄 → 白
float3 heat_color(float h) { return saturate(soft(h, 0.5) * 1.5 * float3(3.0, 3.0, 3.0) - float3(0.0, 1.0, 2.0)); }

// 出している所を、発生源の色で。黒い色でも形が分かるように、少し明るくする
float3 source_color(float2 p) {
	float3 sum = 0.0;
	for (uint k = 0; k < 4; k++) {
		const float4 v = emitted_at(k, p, 1.0, 0.0);
		sum += sources[k].kind == kLayer && sources[k].radius > 0.0 ? lerp(v.a, v.rgb, 0.8) : v.a * lerp(1.0, colors[k].rgb, 0.8);
	}
	return saturate(sum);
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= screen)) return;
	const float2 p = (float2(id.xy) + 0.5) / cell + origin;
	float3 color;
	if (kind == 0) color = velocity_color(velocity_at(velocity, p));
	else if (kind == 1) color = pressure_color(p);
	else if (kind == 2) color = heat_color(blend(heat_around(heat, p)).x);
	else if (kind == 3) color = source_color(p);
	else color = 0.0;
#ifdef F2D_SOLID
	const float covered = saturate(0.5 - solid_nearest(float2(id.xy) + 0.5));
	color = lerp(color, kind == 4 ? 1.0 : 0.3, covered);  // ほかの表示では、灰色で形だけ見せる
#endif
	target[id.xy] = float4(color, 1.0);
}

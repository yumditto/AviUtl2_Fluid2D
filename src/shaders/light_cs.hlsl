// 煙を照らす光を、粗い絵で求める。x は、ライトの方にある煙が光をさえぎる厚さ。zw は、煙のふくらみの傾き（立体感）
#include "smoke.hlsli"
cbuffer Light : register(b2) {
	float2 way;		 // ライトのある向き
	float density;	 // 濃さ（1 = 100%）
	float contrast;	 // コントラスト（1 = 100%）
	float2 span;	 // smoke のいちばん細かい段の、1画素の大きさ（px）
	float2 unused_light;
};
Texture2D<float4> smoke : register(t0);	 // 半分ずつ縮めた煙の量
RWTexture2D<float4> result : register(u0);

static const int kSteps = 22;
static const float kFirst = 4.0, kGrow = 1.14;	// 初めの歩み（px）と、1歩ごとに伸ばす割合。全部で約480px
static const float kShade = 1.0 / 110.0;		// 煙の厚さ1が1px続くと、どれだけ光をさえぎるか

int level_for(float length, int levels) { return clamp(int(round(log2(max(length / span.x, 1.0)))), 0, levels - 1); }
float thick_at(float2 p, int level) { return thickness(dot(small_at(smoke, p, level), 1.0), density, contrast); }
// 煙を、厚いほど手前にふくらんだ山とみなした高さ
float height_at(float2 p, int level) { return log2(1.0 + thick_at(p, level)); }
float2 slope_at(float2 p, float away, int levels) {
	const int level = level_for(away, levels);
	const float2 x = float2(away, 0.0), y = float2(0.0, away);
	return float2(height_at(p + x, level) - height_at(p - x, level), height_at(p + y, level) - height_at(p - y, level)) / (2.0 * away);
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	uint2 count, full;
	uint levels;
	result.GetDimensions(count.x, count.y);
	if (any(id.xy >= count)) return;
	smoke.GetDimensions(0, full.x, full.y, levels);
	const float2 p = to_screen((float2(id.xy) + 0.5) * float2(cells) / float2(count));
	float depth = 0.0, at = 0.0, pace = kFirst;
	[loop] for (int i = 0; i < kSteps; i++) {
		depth += thick_at(p + way * (at + 0.5 * pace), level_for(pace, int(levels))) * pace;
		at += pace;
		pace *= kGrow;
	}
	result[id.xy] = float4(depth * kShade, 0.0, slope_at(p, 8.0, int(levels)) + 2.0 * slope_at(p, 28.0, int(levels)));
}

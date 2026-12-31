// 煙を流し、消えた分を引いて、発生源の煙を足す
// 流れをさかのぼった位置の、まわりの16個を3次で混ぜる。いちばん近い4つの値は超えさせない
#include "sources.hlsli"
#include "solids.hlsli"
Texture2D<float2> velocity : register(t0);
Texture2D<float4> smoke : register(t1);	 // 発生源1〜4の煙の量
RWTexture2D<float4> result : register(u0);
#ifdef F2D_SECOND
Texture2D<float4> ways : register(t2);
#endif
#ifdef F2D_TINT
// 絵の色を使う発生源があるときの、煙の色（その発生源の全部の、色×量の合計）
Texture2D<float4> tint : register(t2);
RWTexture2D<float4> tint_result : register(u1);
// k 番目の発生源は、絵の色を使うか
float has_color(uint k) { return sources[k].kind == kLayer && sources[k].radius > 0.0 ? 1.0 : 0.0; }
#endif

float4 weights(float f) {
	const float f2 = f * f, f3 = f2 * f;
	return float4(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}

// at は煙の画像の上の位置（画素の数）。流れ出る端の外は0
float4 smoke_at(Texture2D<float4> image, float2 at, int2 count) {
	at = clamp(at, -4.0, float2(count) + 4.0) - 0.5;
	const int2 i = int2(floor(at));
	const float2 f = at - float2(i);
#ifndef F2D_NO_ARRAY
	int2 place[4];
	for (int k = 0; k < 4; k++) place[k] = border(i + k - 1, count);
#endif
	const float4 wx = weights(f.x), wy = weights(f.y);
	float4 sum = 0.0, low = 1e9, high = 0.0;
#ifdef F2D_NO_ARRAY
	[unroll]
#endif
	for (int y = 0; y < 4; y++) {
		float4 row = 0.0;
#ifdef F2D_NO_ARRAY
		[unroll]
#endif
		for (int x = 0; x < 4; x++) {
#ifdef F2D_NO_ARRAY
			const float4 v = image[border(i + int2(x, y) - 1, count)];
#else
			const float4 v = image[int2(place[x].x, place[y].y)];
#endif
			row += v * wx[x];
			if ((x == 1 || x == 2) && (y == 1 || y == 2)) {
				low = min(low, v);
				high = max(high, v);
			}
		}
		sum += row * wy[y];
	}
	return clamp(sum, low, high);
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	uint2 count;
	result.GetDimensions(count.x, count.y);
	if (any(id.xy >= count)) return;
	const float2 p = (float2(id.xy) + 0.5) * texel / cell;
#ifdef F2D_SECOND
	const float4 way = ways[id.xy];
	const float2 at = way.xy, carried = way.zw;
#else
	const float2 from = travel(velocity, p, -dt), carried = way_to(from, p) * cell;
	const float2 at = clear_of_solids(from, 1.5 * texel.x) * cell / texel;
#endif
#ifdef F2D_FIRST
	result[id.xy] = float4(at, carried);
	return;
#endif
		// 縁に近すぎると、障害物の中の画素も混ざって、縁に点々が出る
	float4 v = smoke_at(smoke, at, int2(count)) * smoke_keep;
#ifdef F2D_TINT
	const float4 tinted = float4(has_color(0), has_color(1), has_color(2), has_color(3));
	float3 color = max(smoke_at(tint, at, int2(count)).rgb * smoke_keep, 0.0);
#endif
	for (uint k = 0; k < 4; k++) {
		const float4 source = emitted_at(k, p, texel.x, carried);
		const float4 mine = k == uint4(0, 1, 2, 3) ? 1.0 : 0.0;	 // k 番目の数だけ
#ifdef F2D_TINT
		if (dot(tinted, mine) > 0.0 && source.a > 0.0) {
			// 出した分は、今の絵の色にする。前からあった煙は、その分だけ減らす
			const float before = dot(v, tinted), fresh = sources[k].smoke * source.a, own = dot(v, mine);
			color = color * saturate((before - min(own, fresh)) / max(before, 1e-6)) + source.rgb * sources[k].smoke;
		}
#endif
		v = max(v, mine * sources[k].smoke * source.a);
	}
	const float keep = deep_inside(p) ? 0.0 : 1.0;
	result[id.xy] = clamp(finite(v), 0.0, kMaxAmount) * keep;
#ifdef F2D_TINT
	tint_result[id.xy] = float4(clamp(finite(color.rgbb).rgb, 0.0, kMaxAmount) * keep, 0.0);
#endif
}

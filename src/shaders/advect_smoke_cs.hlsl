// 煙を流し、消えた分を引いて、発生源の煙を足す
// 流れをさかのぼった位置の、まわりの16個を3次で混ぜる。いちばん近い4つの値は超えさせない
#include "sources.hlsli"
Texture2D<float2> velocity : register(t0);
Texture2D<float4> smoke : register(t1);	 // 発生源1〜4の煙の量
RWTexture2D<float4> result : register(u0);

float4 weights(float f) {
	const float f2 = f * f, f3 = f2 * f;
	return float4(-0.5 * f3 + f2 - 0.5 * f, 1.5 * f3 - 2.5 * f2 + 1.0, -1.5 * f3 + 2.0 * f2 + 0.5 * f, 0.5 * f3 - 0.5 * f2);
}

// at は煙の画像の上の位置（画素の数）。流れ出る端の外は0
float4 smoke_at(float2 at, int2 count) {
	at = clamp(at, -4.0, float2(count) + 4.0) - 0.5;
	const int2 i = int2(floor(at));
	const float2 f = at - float2(i);
	int2 place[4];
	for (int k = 0; k < 4; k++) place[k] = border(i + k - 1, count);
	const float4 wx = weights(f.x), wy = weights(f.y);
	float4 sum = 0.0, low = 1e9, high = 0.0;
	for (int y = 0; y < 4; y++) {
		float4 row = 0.0;
		for (int x = 0; x < 4; x++) {
			const float4 v = smoke[int2(place[x].x, place[y].y)];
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
	const float2 from = trace(velocity, p, -dt), carried = way_to(from, p) * cell;
	float4 v = smoke_at(from * cell / texel, int2(count)) * smoke_keep;
	for (uint k = 0; k < 4; k++) v = max(v, (k == uint4(0, 1, 2, 3) ? sources[k].smoke : 0.0) * mask_at(k, p, texel.x, carried));  // k 番目の数だけ
	result[id.xy] = clamp(finite(v), 0.0, kMaxAmount);
}

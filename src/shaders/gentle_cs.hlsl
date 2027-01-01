// 流速をならして、細かい波を除く。速い流れをさかのぼるときに使う（fluid.hlsli の drift）
// F2D_ACROSS を付けると横、付けないと縦にならす。横、縦の順に掛けると、升目の真ん中の値になる
#include "fluid.hlsli"
Texture2D<float2> image : register(t0);
RWTexture2D<float2> result : register(u0);

static const float kWide = 2.0;	 // ならす広さ（ガウスの標準偏差、升目の数）

// 流れ出る端と壁の外は、縁の値が続く
int2 at_edge(int2 i, int2 last) { return low == kLoop ? i - cells * int2(floor(float2(i) / float2(cells))) : clamp(i, 0, last); }

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c > cells)) return;
#ifdef F2D_ACROSS
	const int2 way = int2(1, 0);
#else
	const int2 way = int2(0, 1);
#endif
	// ならす向きと同じ向きの流速は、升目の両側の辺にある。もう片方は、ならす向きには升目の真ん中にある
	float2 sum = 0.0, all_weights = 0.0;
	[unroll] for (int n = -4; n <= 5; n++) {
		const float2 away = float(n) - 0.5 * float2(way);
		const float2 weight = exp(-0.5 * away * away / (kWide * kWide)) * (n == 5 ? float2(way) : 1.0);
		const int2 i = c + way * n;
		sum += weight * float2(image[at_edge(i, cells - int2(0, 1))].x, image[at_edge(i, cells - int2(1, 0))].y);
		all_weights += weight;
	}
	result[id.xy] = sum / all_weights;
}

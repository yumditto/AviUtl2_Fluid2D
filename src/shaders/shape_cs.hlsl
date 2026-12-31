// 絵の縁（値が50%の所）までの距離を求める。縁の点を、遠くから順に近くへ配っていく（ジャンプフラッディング）
cbuffer Shape : register(b0) {
	int2 count;
	float2 pixel;	// 1画素の大きさ（px）
	int stage;		// 0=縁の点を探す、1=配る、2=距離にする
	int jump;		// 何画素離れた所から受け取るか
	float farthest;	// これより遠い所は、この距離とみなす（px）
	int unused_shape;
};
Texture2D<float4> image : register(t0);	 // 0 と 2 では絵
Texture2D<float4> edges : register(t1);	 // 1 と 2 では、いちばん近い縁の点（画素の数）
RWTexture2D<float4> result : register(u0);

static const float kNone = -1e6;
static const float kLevel = 0.5;

// c のとなり（side の向き）との間に縁があれば、c からの距離（画素の数）。なければ大きい数
float crossing(int2 c, int2 side, float here) {
	const float there = image[c + side].x;
	return (here > kLevel) != (there > kLevel) ? (kLevel - here) / (there - here) : 1e6;
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c >= count)) return;
	if (stage == 0) {
		const float here = image[c].x;
		const float l = crossing(c, int2(-1, 0), here), r = crossing(c, int2(1, 0), here), u = crossing(c, int2(0, -1), here), d = crossing(c, int2(0, 1), here);
		const float2 a = float2(min(l, r), min(u, d)), way = float2(l < r ? -1.0 : 1.0, u < d ? -1.0 : 1.0);
		const bool2 found = a < 1e5;
		// 横と縦の両方に縁があれば、その2点を通る線の、いちばん近い点
		const float2 foot = all(found) ? a * a.yx * a.yx / max(dot(a, a), 1e-12) : float2(found.x ? a.x : 0.0, found.y ? a.y : 0.0);
		result[c] = any(found) ? float4(float2(c) + foot * way, 0.0, 0.0) : kNone;
		return;
	}
	float2 best = edges[c].xy;
	float least = best.x > kNone * 0.5 ? length((best - float2(c)) * pixel) : 1e6;
	if (stage == 1) {
		for (int y = -1; y <= 1; y++)
			for (int x = -1; x <= 1; x++) {
				const int2 at = c + int2(x, y) * jump;
				if (any(at < 0) || any(at >= count)) continue;
				const float2 edge = edges[at].xy;
				const float away = edge.x > kNone * 0.5 ? length((edge - float2(c)) * pixel) : 1e6;
				if (away >= least) continue;
				least = away;
				best = edge;
			}
		result[c] = float4(best, 0.0, 0.0);
		return;
	}
	result[c] = min(least, farthest) * (image[c].x > kLevel ? -1.0 : 1.0);
}

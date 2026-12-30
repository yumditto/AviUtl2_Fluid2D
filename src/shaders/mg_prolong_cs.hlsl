// 粗い段の答えを、なめらかに広げて足す
#include "multigrid.hlsli"
Texture2D<float> coarse : register(t0);
RWTexture2D<float> pressure : register(u0);

int2 coarse_around(int2 c) {
	const int2 count = size >> 1;
	return low == kLoop ? (c < 0 ? c + count : c >= count ? c - count : c) : c;
}
#ifdef F2D_SOLID
Texture2D<int> parts : register(t2);			 // 粗い段の、1つめと2つめのどちらに入るか（mg_part_cs が作る）
Texture2D<float4> coarse_across : register(t6);	 // 粗い段の辺の通りやすさ
Texture2D<float4> coarse_down : register(t7);

// となりの値との差に、間の通りやすさを掛けた物。ふさがっている方からは広げない
float slope(int2 to, float4 ease, bool behind, int part, float here) {
	const float2 joined = min(behind ? (part == 0 ? ease.xz : ease.yw) : (part == 0 ? ease.xy : ease.zw), 1.0);
	const int2 at = coarse_around(to), count = size >> 1;
	const int4 border = int4(low, high);
	const bool4 there = bool4(at < 0, at >= count);
	if (any(there)) return any(there && border == kOpen) ? -2.0 * here * joined.x : 0.0;  // 流れ出る端の外は、内側の逆の値。壁の外は、同じ値
	return dot(joined, float2(coarse[coarse_spot(at, 0)], coarse[coarse_spot(at, 1)]) - here);
}
#else
float coarse_at(int2 c) {
	const int2 count = size >> 1;
	c = coarse_around(c);
	const bool2 flip = (c < 0 && low == kOpen) || (c >= count && high == kOpen);
	const float v = coarse[clamp(c, 0, count - 1)];
	return flip.x != flip.y ? -v : v;  // 流れ出る角の外は、2回逆にして元の値
}
#endif

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c >= size)) return;
	const int2 near = c >> 1, side = (c & 1) * 2 - 1;
#ifdef F2D_SOLID
	const bool2 behind = side < 0;
	const float4 x = coarse_across[near + int2(c.x & 1, 0)], y = coarse_down[near + int2(0, c.y & 1)];
	[unroll] for (int part = 0; part < kParts; part++) {
		const int to = parts[spot(c, part)];
		if (to != kNobody) {
			const float here = coarse[coarse_spot(near, to)];
			pressure[spot(c, part)] += here + 0.25 * (slope(near + int2(side.x, 0), x, behind.x, to, here) + slope(near + int2(0, side.y), y, behind.y, to, here));
		}
	}
#else
	const float add = 9.0 * coarse_at(near) + 3.0 * (coarse_at(near + int2(side.x, 0)) + coarse_at(near + int2(0, side.y))) + coarse_at(near + side);
	pressure[c] += add / 16.0;
#endif
}

// 粗い段の答えを、なめらかに広げて足す
#include "multigrid.hlsli"
Texture2D<float> coarse : register(t0);
RWTexture2D<float> pressure : register(u0);

float coarse_at(int2 c) {
	const int2 count = size >> 1;
	c = low == kLoop ? (c < 0 ? c + count : c >= count ? c - count : c) : c;
	const bool2 flip = (c < 0 && low == kOpen) || (c >= count && high == kOpen);
	const float v = coarse[clamp(c, 0, count - 1)];
	return flip.x != flip.y ? -v : v;  // 流れ出る角の外は、2回逆にして元の値
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c >= size)) return;
	const int2 near = c >> 1, side = (c & 1) * 2 - 1;
	const float add = 9.0 * coarse_at(near) + 3.0 * (coarse_at(near + int2(side.x, 0)) + coarse_at(near + int2(0, side.y))) + coarse_at(near + side);
	pressure[c] += add / 16.0;
}

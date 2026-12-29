// いちばん粗い段（32×32 以下）を、1回の命令の中で最後まで解く
#include "multigrid.hlsli"
Texture2D<float> right : register(t0);
RWTexture2D<float> result : register(u0);

static const int kSide = 32, kRow = kSide + 2, kRounds = 24;
groupshared float g_pressure[kRow * kRow];	// まわりに1つずつ0を置く
groupshared float g_right[kSide * kSide];

[numthreads(kSide, kSide, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	const bool inside = all(c < size);
	const int at = (c.y + 1) * kRow + c.x + 1;
	g_right[c.y * kSide + c.x] = inside ? right[c] : 0.0;
	g_pressure[at] = 0.0;
	if (c.x == 0) g_pressure[at - 1] = 0.0;
	if (c.y == 0) g_pressure[at - kRow] = 0.0;
	if (c.x == kSide - 1) g_pressure[at + 1] = 0.0;
	if (c.y == kSide - 1) g_pressure[at + kRow] = 0.0;
	const float w = weight(c);
	for (int i = 0; i < kRounds * 2; i++) {
		GroupMemoryBarrierWithGroupSync();
		if (inside && ((c.x + c.y + i) & 1) == 0) {
			const float sum = g_pressure[at - 1] + g_pressure[at + 1] + g_pressure[at - kRow] + g_pressure[at + kRow];
			g_pressure[at] = lerp(g_pressure[at], (sum - g_right[c.y * kSide + c.x]) / w, relax);
		}
	}
	GroupMemoryBarrierWithGroupSync();
	if (inside) result[c] = g_pressure[at];
}

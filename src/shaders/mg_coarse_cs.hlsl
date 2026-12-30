// いちばん粗い段（32×32 以下）を、1回の命令の中で最後まで解く
#include "multigrid.hlsli"
Texture2D<float> right : register(t0);
RWTexture2D<float> result : register(u0);

static const int kSide = 32, kRow = kSide + 2;
groupshared float g_pressure[kRow * kRow];	// まわりに1つずつ0を置く
groupshared float g_right[kSide * kSide];
groupshared float g_mean;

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
	if (all(c == 0)) g_mean = 0.0;
	if (closed) {
		// 出口がないので、出入りの合計を0にする（膨らんだ分は、全体で同じ量ずつ縮む）
		GroupMemoryBarrierWithGroupSync();
		if (all(c == 0)) {
			float sum = 0.0;
			for (int k = 0; k < kSide * kSide; k++) sum += g_right[k];
			g_mean = sum / float(size.x * size.y);
		}
	}
	const float w = weight(c);
	const int2 before = around(c - 1) + 1, after = around(c + 1) + 1;
	const int left = (c.y + 1) * kRow + before.x, right_of = (c.y + 1) * kRow + after.x, up = before.y * kRow + c.x + 1, down = after.y * kRow + c.x + 1;
	[loop] for (int i = 0; i < int(rounds) * 2; i++) {
		GroupMemoryBarrierWithGroupSync();
		if (inside && ((c.x + c.y + i) & 1) == 0) {
			const float sum = share.x * (g_pressure[left] + g_pressure[right_of]) + share.y * (g_pressure[up] + g_pressure[down]);
			g_pressure[at] = lerp(g_pressure[at], (sum - g_right[c.y * kSide + c.x] + g_mean) / w, relax);
		}
	}
	GroupMemoryBarrierWithGroupSync();
	if (inside) result[c] = g_pressure[at];
}

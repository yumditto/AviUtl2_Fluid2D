// いちばん粗い段（32×32 以下）を、1回の命令の中で最後まで解く
#include "multigrid.hlsli"
Texture2D<float> right : register(t0);
RWTexture2D<float> result : register(u0);

static const int kSide = 32, kRow = kSide + 2, kCells = kSide * kSide, kPlaces = kRow * kRow;
groupshared float g_pressure[kPlaces * kParts];	 // まわりに1つずつ0を置く
groupshared float g_right[kCells * kParts];
groupshared float g_mean;
groupshared uint g_count;	// 圧力を置く所の数

[numthreads(kSide, kSide, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	const int at = (c.y + 1) * kRow + c.x + 1, cell = c.y * kSide + c.x;
	bool inside[kParts];
	int part;
	[unroll] for (part = 0; part < kParts; part++) {
		const int first = part * kPlaces;
		inside[part] = all(c < size) && !blocked(c, part);
		g_right[part * kCells + cell] = inside[part] ? right[spot(c, part)] : 0.0;
		g_pressure[first + at] = 0.0;
		if (c.x == 0) g_pressure[first + at - 1] = 0.0;
		if (c.y == 0) g_pressure[first + at - kRow] = 0.0;
		if (c.x == kSide - 1) g_pressure[first + at + 1] = 0.0;
		if (c.y == kSide - 1) g_pressure[first + at + kRow] = 0.0;
	}
	if (all(c == 0)) {
		g_mean = 0.0;
		g_count = 0;
	}
	if (closed) {
		// 出口がないので、出入りの合計を0にする（膨らんだ分は、全体で同じ量ずつ縮む）
		GroupMemoryBarrierWithGroupSync();
		[unroll] for (part = 0; part < kParts; part++)
			if (inside[part]) InterlockedAdd(g_count, 1u);
		GroupMemoryBarrierWithGroupSync();
		if (all(c == 0)) {
			float sum = 0.0;
			for (int k = 0; k < kCells * kParts; k++) sum += g_right[k];
			g_mean = sum / float(max(g_count, 1u));
		}
	}
	float w[kParts];
	[unroll] for (part = 0; part < kParts; part++) w[part] = weight(c, part);
#ifdef F2D_SOLID
	float4 x[kParts], y[kParts];
	[unroll] for (part = 0; part < kParts; part++) {
		x[part] = share.x * beside(c, part);
		y[part] = share.y * above(c, part);
	}
	static const int kNext = (kParts - 1) * kPlaces;  // 2つめの圧力の置き場所
#endif
	const int2 before = around(c - 1) + 1, after = around(c + 1) + 1;
	const int left = (c.y + 1) * kRow + before.x, right_of = (c.y + 1) * kRow + after.x, up = before.y * kRow + c.x + 1, below = after.y * kRow + c.x + 1;
	[loop] for (int i = 0; i < int(rounds.x) * 2; i++) {
		GroupMemoryBarrierWithGroupSync();
		if (((c.x + c.y + i) & 1) == 0) {
			[unroll] for (part = 0; part < kParts; part++)
				if (inside[part]) {
#ifdef F2D_SOLID
					const float sum = dot(x[part], float4(g_pressure[left], g_pressure[kNext + left], g_pressure[right_of], g_pressure[kNext + right_of])) +
									  dot(y[part], float4(g_pressure[up], g_pressure[kNext + up], g_pressure[below], g_pressure[kNext + below]));
#else
					const float sum = share.x * (g_pressure[left] + g_pressure[right_of]) + share.y * (g_pressure[up] + g_pressure[below]);
#endif
					const int here = part * kPlaces + at;
					g_pressure[here] = lerp(g_pressure[here], (sum - g_right[part * kCells + cell] + g_mean) / w[part], relax);
				}
		}
	}
	GroupMemoryBarrierWithGroupSync();
	if (all(c < size))
		[unroll] for (part = 0; part < kParts; part++) result[spot(c, part)] = inside[part] ? g_pressure[part * kPlaces + at] : 0.0;
}

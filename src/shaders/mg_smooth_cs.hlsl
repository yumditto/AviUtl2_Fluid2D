// 市松模様の片方ずつ、まわりの値から直すことを、全部の升目に2回する。初めの値（before）がつながっていなければ、0から始める
// 1色ごとに命令を分けると、小さい段ではGPUが待つ時間ばかりになる。そこで 32×32 の升目をまとめて読み、1回の命令の中で直す。
// 直すたびに、外側から升目1つずつ、外の値が足りなくて正しくなくなるので、真ん中の 24×24 だけを書く。答えは、1色ずつ直すのとまったく同じ
#include "multigrid.hlsli"
Texture2D<float> right : register(t0);
Texture2D<float> before : register(t1);
RWTexture2D<float> result : register(u0);

static const int kSweeps = 4, kSide = 32, kInner = kSide - 2 * kSweeps, kPlaces = kSide * kSide;	 // kInner は sim/multigrid.cpp と同じ値
groupshared float g_pressure[kPlaces * kParts];

[numthreads(kSide, kSide, 1)]
void csmain(uint3 group : SV_GroupID, uint3 id : SV_GroupThreadID) {
	const int2 place = int2(id.xy), at = int2(group.xy) * kInner + place - kSweeps, c = around(at);
	const int here = place.y * kSide + place.x;
	const bool exists = all(c >= 0 && c < size), surrounded = all(place > 0 && place < kSide - 1);
	float r[kParts], w[kParts], p[kParts];
	int part;
	[unroll] for (part = 0; part < kParts; part++) {
		r[part] = exists ? right[spot(c, part)] : 0.0;
		w[part] = weight(c, part);
		p[part] = exists ? before[spot(c, part)] : 0.0;
		g_pressure[part * kPlaces + here] = p[part];
	}
#ifdef F2D_SOLID
	float4 x[kParts], y[kParts];
	[unroll] for (part = 0; part < kParts; part++) {
		x[part] = beside(c, part);
		y[part] = above(c, part);
	}
	static const int kNext = (kParts - 1) * kPlaces;  // 2つめの圧力の置き場所
#endif
	[unroll] for (int i = 0; i < kSweeps; i++) {
		GroupMemoryBarrierWithGroupSync();
		if (exists && surrounded && ((at.x + at.y + i) & 1) == 0) {
			const int left = here - 1, next = here + 1, up = here - kSide, below = here + kSide;
			[unroll] for (part = 0; part < kParts; part++) {
#ifdef F2D_SOLID
				const float sum = share.x * dot(x[part], float4(g_pressure[left], g_pressure[kNext + left], g_pressure[next], g_pressure[kNext + next])) +
								  share.y * dot(y[part], float4(g_pressure[up], g_pressure[kNext + up], g_pressure[below], g_pressure[kNext + below]));
#else
				const float sum = share.x * (g_pressure[left] + g_pressure[next]) + share.y * (g_pressure[up] + g_pressure[below]);
#endif
				p[part] = (sum - r[part]) / w[part];
				g_pressure[part * kPlaces + here] = p[part];
			}
		}
	}
	if (exists && all(place >= kSweeps && place < kSweeps + kInner) && all(at == c))
		[unroll] for (part = 0; part < kParts; part++) result[spot(c, part)] = p[part];
}

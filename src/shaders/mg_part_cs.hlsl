// 障害物があるとき、細かい段の圧力が、粗い段の升目の、1つめと2つめのどちらに入るかを決める
// 組0は1つめ、組1は2つめ。組2からは、となりの粗い升目を通って多くつながっている方に入れる。
// （壁の反対側の空気とまとめてしまうと、壁を流れが抜けて、囲まれた所の圧力がなかなか決まらない）
#include "multigrid.hlsli"
Texture2D<int> groups : register(t2);  // mg_group_cs が作る
RWTexture2D<int> result : register(u0);

// 粗い升目の1つの縁を通るつながりを見て、組2〜5と組6・7が、組0と組1のどちらに近いかを足す（近いほど、プラスが組0、マイナスが組1）
// face は縁の、細かい段の辺の番号。behind は、辺の手前（左か上）が自分のとき
void lean(int2 face, int2 step, bool behind, inout float4 toward, inout float2 toward2) {
	int4 mine[2], other[2];
	float4 ease[2];
	[unroll] for (int i = 0; i < 2; i++) {
		const int2 f = face + (step.x ? int2(0, i) : int2(i, 0)), a = around(f - step), b = around(f);
		const int4 from = int2(groups[spot(a, 0)], kParts > 1 ? groups[spot(a, 1)] : kNobody).xxyy, to = int2(groups[spot(b, 0)], kParts > 1 ? groups[spot(b, 1)] : kNobody).xyxy;
		const bool outside = any(a < 0) || any(b >= size);
		ease[i] = outside ? 0.0 : step.x ? across_at(f) : down_at(f);
		mine[i] = behind ? from : to;
		other[i] = behind ? to : from;
	}
	[loop] for (int k = 0; k < 4 * kParts; k++) {	// となりの粗い升目の、組 k を通るつながり
		const float4 a = other[0] == k ? ease[0] : 0.0, b = other[1] == k ? ease[1] : 0.0;
		const float zero = dot(a, mine[0] == 0) + dot(b, mine[1] == 0), one = dot(a, mine[0] == 1) + dot(b, mine[1] == 1);
		const float4 rest = float4(dot(a, mine[0] == 2) + dot(b, mine[1] == 2), dot(a, mine[0] == 3) + dot(b, mine[1] == 3), dot(a, mine[0] == 4) + dot(b, mine[1] == 4), dot(a, mine[0] == 5) + dot(b, mine[1] == 5));
		const float2 rest2 = float2(dot(a, mine[0] == 6) + dot(b, mine[1] == 6), dot(a, mine[0] == 7) + dot(b, mine[1] == 7));
		toward += min(rest, zero) - min(rest, one);
		toward2 += min(rest2, zero) - min(rest2, one);
	}
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy) * 2;	 // size は細かい段の大きさ
	if (any(c >= size)) return;
	int group[4 * kParts];
	int most = 0, i, s;
	[unroll] for (i = 0; i < 4; i++)
		[unroll] for (s = 0; s < kParts; s++) {
			group[i * kParts + s] = groups[spot(c + int2(i & 1, i >> 1), s)];
			most = max(most, group[i * kParts + s]);
		}
	float4 toward = 0.0;
	float2 toward2 = 0.0;
	[branch] if (most > 1) {
		lean(c, int2(1, 0), false, toward, toward2);
		lean(c + int2(2, 0), int2(1, 0), true, toward, toward2);
		lean(c, int2(0, 1), false, toward, toward2);
		lean(c + int2(0, 2), int2(0, 1), true, toward, toward2);
	}
	[unroll] for (i = 0; i < 4; i++)
		[unroll] for (s = 0; s < kParts; s++) {
			const int g = group[i * kParts + s];
			const float near_first = dot(toward, g == int4(2, 3, 4, 5)) + dot(toward2, g == int2(6, 7));
			result[spot(c + int2(i & 1, i >> 1), s)] = g < 2 ? g : near_first > 0.0 ? 0 : 1;
		}
}

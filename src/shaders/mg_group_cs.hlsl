// 障害物があるとき、粗い段の升目に入る2×2個の升目を、通れる辺でつながった組に分ける。大きい組から0、1、2…と番号を付ける
#include "multigrid.hlsli"
RWTexture2D<int> result : register(u0);

static const int kCount = 4 * kParts;  // 粗い段の升目1つに入る、細かい段の圧力の数

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy) * 2;	 // size は細かい段の大きさ
	if (any(c >= size)) return;
	int i, j, k, s, t;
	float w[kCount];	   // 差に掛ける数の合計
	uint joined[kCount];   // つながっている物の印
	[unroll] for (i = 0; i < 4; i++)
		[unroll] for (s = 0; s < kParts; s++) {
			w[i * kParts + s] = open_weight(c + int2(i & 1, i >> 1), s);
			joined[i * kParts + s] = 1u << (i * kParts + s);
		}
	[unroll] for (k = 0; k < 2; k++) {
		const float4 x = across_at(c + int2(1, k)), y = down_at(c + int2(k, 1));
		[unroll] for (s = 0; s < kParts; s++)
			[unroll] for (t = 0; t < kParts; t++) {
				const int left = k * 2 * kParts + s, right = (k * 2 + 1) * kParts + t, up = k * kParts + s, low_one = (k + 2) * kParts + t;
				const bool beside_open = x[s * 2 + t] > 0.0, above_open = y[s * 2 + t] > 0.0;
				joined[left] |= beside_open ? 1u << right : 0u;
				joined[right] |= beside_open ? 1u << left : 0u;
				joined[up] |= above_open ? 1u << low_one : 0u;
				joined[low_one] |= above_open ? 1u << up : 0u;
			}
	}
	[unroll] for (k = 0; k < kCount; k++)
		[unroll] for (i = 0; i < kCount; i++) joined[i] |= (joined[i] >> k & 1u) != 0u ? joined[k] : 0u;
	// 組ごとの合計と、大きい方から何番目か
	float total[kCount];
	[unroll] for (i = 0; i < kCount; i++) {
		total[i] = 0.0;
		[unroll] for (j = 0; j < kCount; j++) total[i] += (joined[i] >> j & 1u) != 0u ? w[j] : 0.0;
	}
	[unroll] for (i = 0; i < 4; i++)
		[unroll] for (s = 0; s < kParts; s++) {
			const int me = i * kParts + s;
			int rank = 0;
			[unroll] for (j = 0; j < kCount; j++) {
				const bool first = (joined[j] & ((1u << j) - 1u)) == 0u, other = (joined[me] >> j & 1u) == 0u;	 // 組のいちばん若い番号だけを、1回ずつ数える
				rank += first && other && (total[j] > total[me] || (total[j] == total[me] && (1u << j) < joined[me])) ? 1 : 0;
			}
			result[spot(c + int2(i & 1, i >> 1), s)] = w[me] == 0.0 ? kNobody : rank;
		}
}

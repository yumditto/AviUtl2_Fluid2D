// 残りを求め、2×2個の分を足して粗い段の右辺にする
#include "multigrid.hlsli"
Texture2D<float> right : register(t0);
Texture2D<float> pressure : register(t1);
#ifdef F2D_SOLID
Texture2D<int> parts : register(t2);  // 粗い段の、1つめと2つめのどちらに入るか（mg_part_cs が作る）
#endif
RWTexture2D<float> coarse : register(u0);

float residual(int2 c, int part) {
	if (blocked(c, part)) return 0.0;
	return right[spot(c, part)] - (NEIGHBORS(pressure, c, part) - weight(c, part) * pressure[spot(c, part)]);
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy) * 2;	 // size は細かい段の大きさ
	if (any(c >= size)) return;
#ifdef F2D_SOLID
	float2 sum = 0.0;
	for (int i = 0; i < 4; i++)
		[unroll] for (int part = 0; part < kParts; part++) {
			const int2 from = c + int2(i & 1, i >> 1);
			const int to = parts[spot(from, part)];
			sum += residual(from, part) * float2(to == 0, to == 1);
		}
	coarse[coarse_spot(id.xy, 0)] = sum.x;
	coarse[coarse_spot(id.xy, 1)] = sum.y;
#else
	coarse[id.xy] = residual(c, 0) + residual(c + int2(1, 0), 0) + residual(c + int2(0, 1), 0) + residual(c + int2(1, 1), 0);
#endif
}

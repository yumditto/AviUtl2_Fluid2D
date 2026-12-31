// 升目の辺ごとに、障害物でふさがれずに開いている割合を求める
#define F2D_SOLID
#include "solids.hlsli"
RWTexture2D<float2> result : register(u0);

// 辺 a-b の、開いている割合。4つに分け、それぞれの両端の、縁までの距離から求める
float open_part(float2 a, float2 b) {
	const float reach = length(b - a), middle = solid_nearest(0.5 * (a + b));
	if (middle > reach) return 1.0;
	if (middle < -reach) return 0.0;
	float sum = 0.0, before = solid_nearest(a);
	for (int i = 1; i <= 4; i++) {
		const float here = solid_nearest(lerp(a, b, float(i) * 0.25));
		const float inner = max(before, 0.0) + max(here, 0.0);	 // 縁が途中を横切るなら、外側にある分の割合
		sum += before < 0.0 && here < 0.0 ? 0.0 : before >= 0.0 && here >= 0.0 ? 1.0 : inner / max(abs(before) + abs(here), 1e-6);
		before = here;
	}
	// 細いすき間は、圧力がなかなか決まらないので、ふさがっているとみなす
	const float part = saturate((sum * 0.25 - 0.1) / 0.9);
	return part < 0.02 ? 0.0 : part;
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(int2(id.xy) > cells)) return;
	const float2 p = to_screen(float2(face(int2(id.xy))));
	result[id.xy] = float2(open_part(p, p + float2(0.0, cell.y)), open_part(p, p + float2(cell.x, 0.0)));
}

// 升目ごとの、出ていく量と入る量の差（圧力の式の右辺）。発生源の「放射」と、力の場の「押し出し」の分だけ膨らみ、「引き寄せ」の分だけ縮むようにする
#include "motion.hlsli"
#include "sources.hlsli"
#include "solids.hlsli"
Texture2D<float2> velocity : register(t0);
RWTexture2D<float> result : register(u0);

// 升目 c の左の辺（x）と上の辺（y）を通る量。障害物でふさがれた分は、障害物の速さで動く
float2 through(int2 c) {
#ifdef F2D_SOLID
	const float2 a = open[c];
	return all(a >= 1.0) ? velocity[c] : lerp(solid_at_faces(c), velocity[c], a);
#else
	return velocity[c];
#endif
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	const int2 c = int2(id.xy);
	if (any(c >= cells)) return;
	const float2 v = through(c);
	float sum = (through(c + int2(1, 0)).x - v.x) * slope.x + (through(c + int2(0, 1)).y - v.y) * slope.y;
	float room = size;
#ifdef F2D_SOLID
	room *= saturate(0.5 + solid_nearest(to_screen(float2(c) + 0.5)) / size);	 // 障害物の中では膨らまない
#endif
	for (uint k = 0; k < 4; k++)
		if (sources[k].expand != 0.0) sum -= sources[k].expand * mask_at(k, float2(c) + 0.5, size) * room;
	for (uint n = 0; n < 4; n++) sum -= field_growth(n, to_screen(float2(c) + 0.5), around_px()) * room;
	result[c] = sum;
}

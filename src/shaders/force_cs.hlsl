// 熱い所を上へ押し、発生源の勢いを足す
#include "sources.hlsli"
Texture2D<float2> velocity : register(t0);
Texture2D<float2> heat : register(t1);
RWTexture2D<float2> result : register(u0);

// 発生源の中では、勢いの向きの速さを、少なくとも勢いの強さまで上げる（分割数を変えても強さが変わらない）
// p は辺の真ん中、v はそこの流速。axis の値だけを返す
float pushed(uint axis, float2 p, float2 v) {
	for (uint k = 0; k < 4; k++) {
		const float mask = mask_at(k, p, size);
		if (mask <= 0.0) continue;
		const float2 push = source_push(sources[k], to_screen(p));
		const float speed = length(push);
		if (speed <= 0.0) continue;
		const float2 way = push / speed;
		v += way * max(speed * mask - dot(v, way), 0.0);
	}
	return v[axis];
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(int2(id.xy) > cells)) return;
	const int2 c = face(int2(id.xy));
	const float2 p = float2(c), before = velocity[c];
	const float warm = 0.5 * (heat[c].x + heat[border(c - int2(0, 1), cells)].x);  // 計算の範囲の外は0
	const float lift = buoyancy * dt * warm;
	float2 v = before;
	if (c.x < cells.x) v.y = pushed(1, p + float2(0.5, 0.0), float2(velocity_axis(velocity, 0, p + float2(0.5, 0.0)), before.y - lift));
	if (c.y < cells.y) v.x = pushed(0, p + float2(0.0, 0.5), float2(before.x, velocity_axis(velocity, 1, p + float2(0.0, 0.5))));
	result[id.xy] = stop_at_walls(c, v);
}

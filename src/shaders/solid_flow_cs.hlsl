// 障害物の中の辺と、縁にかかってほとんどふさがった辺に、まわりの流れを広げる。縁を横切る向きは障害物と同じ速さ、縁に沿う向きは「すべり」の分だけ、まわりの流れの速さ
#define F2D_SOLID
#include "solids.hlsli"
Texture2D<float2> velocity : register(t0);
RWTexture2D<float2> result : register(u0);

// 狭くなった辺の流速は、狭いから速いだけなのに、そのまま流すと升目1つの幅の噴き出しに化ける。それがまた狭い所から吸い込み、
// どこまでも速くなる。そこで、狭いほど、まわりの流れに置き換える
float2 trusted(float2 part) { return part * part; }

// 開いている辺だけから読んだ流速（axis の向き）。w は、開いている辺の重み
float open_velocity(uint axis, float2 p, out float w) {
	p -= axis == 0 ? float2(0.0, 0.5) : float2(0.5, 0.0);
	const int2 at = int2(floor(p)), last = cells - int2(axis == 0 ? 0 : 1, axis == 0 ? 1 : 0);
	const float2 f = p - float2(at);
	float sum = 0.0;
	w = 0.0;
	for (int y = 0; y < 2; y++)
		for (int x = 0; x < 2; x++) {
			const int2 c = low == kLoop ? around(at + int2(x, y), cells) : clamp(at + int2(x, y), 0, last);
			const float2 part = float2(x == 0 ? 1.0 - f.x : f.x, y == 0 ? 1.0 - f.y : f.y);
			const float mine = trusted(open[c])[axis] * part.x * part.y;
			sum += mine * velocity[c][axis];
			w += mine;
		}
	return sum / max(w, 1e-6);
}

// 辺の真ん中 p（升目の位置）の流速
float2 spread(float2 p) {
	uint k;
	const float2 s = to_screen(p);
	const float away = solid_nearest(s, k);
	const float2 own = solid_velocity(k, s);
	if (away < -4.0 * size) return own;
	const float2 way = way_out(k, s), q = p + way * (0.75 * size - away) / cell;
	float2 w;
	const float2 v = float2(open_velocity(0, q, w.x), open_velocity(1, q, w.y));
	if (any(w < 0.05)) return own;
	const float2 past = v - own;
	return own + (past - way * dot(past, way)) * (1.0 - solids[k].grip);
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(int2(id.xy) > cells)) return;
	const int2 c = face(int2(id.xy));
	const float2 keep = trusted(open[c]);
	float2 v = velocity[c];
	if (keep.x < 1.0 && c.y < cells.y) v.x = lerp(spread(float2(c) + float2(0.0, 0.5)).x, v.x, keep.x);
	if (keep.y < 1.0 && c.x < cells.x) v.y = lerp(spread(float2(c) + float2(0.5, 0.0)).y, v.y, keep.y);
	result[id.xy] = stop_at_walls(c, v);
}

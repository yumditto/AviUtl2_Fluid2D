// 流れを動かす力（上がる力・重さ・渦・乱流・力の場・風の変わった分）と、発生源の勢いを足す
// F2D_MELT を付けると「流体化」の物で、絵を溶かして落とす。F2D_MAP も付けると、煙と熱と発生源の代わりに、絵の濃さ（cover_cs）を見る
#include "motion.hlsli"
#include "sources.hlsli"
#include "solids.hlsli"
Texture2D<float2> velocity : register(t0);
#ifdef F2D_MELT
#include "sheet.hlsli"
#endif
#ifdef F2D_MAP
Texture2D<float> cover : register(t2);
#else
Texture2D<float2> heat : register(t1);
Texture2D<float4> smoke : register(t2);
#endif
Texture2D<float2> eddies : register(t12);  // 升目の角ごとの、回る速さ（x）と、乱流の模様（y）。eddy_cs が作る
RWTexture2D<float2> result : register(u0);

// 発生源の中では、勢いの向きの速さを、少なくとも勢いの強さまで上げる（分割数を変えても強さが変わらない）
// p は辺の真ん中、v はそこの流速
float2 pushed(float2 p, float2 v) {
#ifndef F2D_MAP
	for (uint k = 0; k < 4; k++) {
		const float mask = emitted_at(k, p, size, v * dt).a;  // 前の回からここまで流れてきた跡にも出す（熱と同じ）
		if (mask <= 0.0) continue;
		const float2 push = source_push(sources[k], to_screen(p));
		const float speed = length(push);
		if (speed <= 0.0) continue;
		const float2 way = push / speed;
		v += way * max(speed * mask - dot(v, way), 0.0);
	}
#endif
	return v;
}

#ifdef F2D_MELT
// 溶けた絵が落ちる速さ（強さ100%のいちばん速い所を1とする）。落ちる向きに長い筋ごとに、速さが違う
float drip(float2 p) {
	static const float kAcross = 75.0, kAlong = 1500.0;	// 筋の太さと長さ（px）
	const float2 d = p - 0.5 * around_px(), side = float2(-melt_way.y, melt_way.x);
	const float3 q = float3(dot(d, side) / kAcross, dot(d, melt_way) / kAlong, drip_time * 0.15);
	const float n = 0.65 * smooth_noise(q, 7001u + seed * 2u) + 0.35 * smooth_noise(q * float3(2.3, 1.7, 1.0) + 31.0, 7002u + seed * 2u);
	const float s = smoothstep(0.25, 0.8, n);
	return 0.15 + 0.85 * s * s;
}
// 粘る物が溶けて落ちるように、流れの全体を、落ちる速さに近づける
float2 melted(float2 p, float2 v) {
	static const float kGrip = 6.0;	 // 1秒に、差の e^-6 だけが残る速さで近づく
	[branch] if (melt > 0.0) v += (wind + melt_way * (melt * drip(to_screen(p))) - v) * (1.0 - exp(-kGrip * dt));
	return v;
}
#endif

// 力の場の中では、渦巻きの回る速さか、帯の吹く速さまで、少しずつ上げる（もう速い流れは、弱めない）
float2 driven(float2 p, float2 v) {
	static const float kGrip = 6.0;	 // 1秒に、足りない分の e^-6 だけが残る速さで近づく
	for (int k = 0; k < 4; k++) {
		const Field field = fields[k];
		if (field.kind != kSwirl && field.kind != kBlow) continue;
		const float2 d = from_field(field, to_screen(p), around_px());
		const float away = field.kind == kSwirl ? length(d) : abs(dot(d, float2(-field.way.y, field.way.x)));
		if (away >= field.reach || away <= 0.0 && field.kind == kSwirl) continue;
		// 渦巻きは、真ん中ほど遅い（円盤のように回る）。風に乗った渦になるように、風を除いた速さで比べる
		float2 way = field.way * sign(field.power), own = v;
		float speed = abs(field.power) * field_mask(field, away);
		if (field.kind == kSwirl) {
			way = float2(-d.y, d.x) / away * sign(field.power);
			own = v - wind;
			speed *= away / field.reach;
		}
		v += way * max(speed - dot(own, way), 0.0) * (1.0 - exp(-kGrip * dt));
	}
	return v;
}

// 障害物の縁の近くの流れを、「すべり」の足りない分だけ、障害物の速さに近づける。away は縁までの距離、k はその障害物
float2 gripped(float2 p, float2 v, float away, uint k) {
#ifdef F2D_SOLID
	const float band = max(1.5 * size, 4.0);
	if (away >= band || solids[k].grip <= 0.0) return v;
	const float2 own = solid_velocity(k, to_screen(p));
	const float slip = 1.0 - solids[k].grip * (1.0 - max(away, 0.0) / band);
	return own + (v - own) * pow(max(slip, 0.0), dt * 60.0);	 // 分割数を変えても、強さが変わらない
#else
	return v;
#endif
}

// 位置 p のまわりの、煙の量の合計
float smoke_around(float2 p) {
#ifdef F2D_MAP
	float all = 0.0;
	[unroll] for (int n = 0; n < 4; n++) all += cover[border(int2(floor(p + float2((n & 1) - 0.5, (n >> 1) - 0.5) * 0.5)), cells)];
	return all * 0.25;
#else
	uint2 count;
	smoke.GetDimensions(count.x, count.y);
	float sum = 0.0;
	[unroll] for (int k = 0; k < 4; k++) {
		const float2 at = (p + float2((k & 1) - 0.5, (k >> 1) - 0.5) * 0.5) * cell / texel;
		sum += dot(smoke[border(int2(floor(at)), int2(count))], 1.0);
	}
	return sum * 0.25;
#endif
}

// 計算の範囲の端（つながる端のほか）までの、升目の数
float edge_distance(float2 p) {
	const float2 d = low == kLoop ? 1e6 : min(p, float2(cells) - p);
	return min(d.x, d.y);
}

float2 eddy(int2 c) { return eddies[low == kLoop ? around(c, cells) : clamp(c, 0, cells)]; }

// 升目 c の左の辺（axis が0）か、上の辺（1）を横切る向きの加速（px/秒²）。away は障害物の縁までの距離（px）
float acceleration(uint axis, int2 c, float away) {
	static const float kCalm = 0.05;  // 回る速さの変わり方がこれより小さい所（1/秒/px）は、渦とみなさない
	const int2 side = axis == 0 ? int2(1, 0) : int2(0, 1), along = side.yx;	 // 辺を横切る向きと、辺に沿う向き
	const float across = dot(cell, float2(side)), length_of = dot(cell, float2(along));
#ifdef F2D_MAP
	float a = 0.0, amount = 0.0;
#else
	const float warm = 0.5 * (heat[c].x + heat[border(c - side, cells)].x);	 // 計算の範囲の外は0
	float a = dot(lift, float2(side)) * warm, amount = 0.0;
#endif
	[branch] if (any(sink != 0.0) || (stir > 0.0 && only_smoke > 0.0)) amount = smoke_around(float2(c) + 0.5 * float2(along));
	a += dot(sink, float2(side)) * amount;
	[branch] if (swirl > 0.0 || stir > 0.0) {
		const float2 one = eddy(c), two = eddy(c + along);
		// 回る速さが強くなる向き（辺を横切る向きと、辺に沿う向き）。渦の真ん中へ向く
		const float before = abs(eddy(c - side).x) + abs(eddy(c - side + along).x), after = abs(eddy(c + side).x) + abs(eddy(c + side + along).x);
		const float2 inward = float2((after - before) / (4.0 * across), (abs(two.x) - abs(one.x)) / length_of);
		// 渦の強調（vorticity confinement）：真ん中へ向く向きと直角に、回る向きへ押す
		float turn_by = swirl * 0.5 * (one.x + two.x) * inward.y / (length(inward) + kCalm);
		// 壁や障害物の縁では、縁に沿う流れを渦と間違えて、どこまでも速くする。縁から升目1つまでは0、4つから先は全部
		turn_by *= saturate((min(away / size, edge_distance(float2(c) + 0.5 * float2(along))) - 1.0) / 3.0);
		const float mask = only_smoke > 0.0 ? amount / (amount + 0.1) : 1.0;
		a += (axis == 0 ? 1.0 : -1.0) * (turn_by + mask * (two.y - one.y) / length_of);
	}
	return a;
}

// 辺の真ん中 p の流速 v に、力を足す。a は axis の向きの加速
float moved(uint axis, int2 c, float2 p, float2 v) {
	uint k = 0;
	float away = 1e6;
#ifdef F2D_SOLID
	away = solid_nearest(to_screen(p), k);
#endif
	const float more = acceleration(axis, c, away) * dt;
	v += (axis == 0 ? float2(more, 0.0) : float2(0.0, more)) + gust;
	// 障害物や発生源で弱まった風を、ゆっくり元の速さに戻す（つながる端では、外から新しい風が入らないため）。風と直角の流れは変えない
	static const float kRecover = 0.3;	// 1秒に戻る割合
	const float blow = dot(wind, wind);
	if (blow > 0.0) v += wind * (1.0 - dot(v, wind) / blow) * (1.0 - exp(-kRecover * dt));
	// 渦と乱流は、いつまでもかき混ぜ続けるので、出口のない画面ではどこまでも速くなる。速いほど強い、ごく弱い抵抗を付ける
	static const float kGlide = 20000.0;  // 抵抗で3分の1の速さになるまでに進む長さ（px）
	if (swirl > 0.0 || stir > 0.0) v = wind + (v - wind) / (1.0 + length(v - wind) * dt / kGlide);
#ifdef F2D_MELT
	v = melted(p, v);
#endif
	v = driven(p, v);
	return gripped(p, pushed(p, v), away, k)[axis];
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(int2(id.xy) > cells)) return;
	const int2 c = face(int2(id.xy));
	const float2 before = velocity[c];
	float2 v = before;
	if (c.x < cells.x) {
		const float2 p = float2(c) + float2(0.5, 0.0);
		v.y = moved(1, c, p, float2(velocity_axis(velocity, 0, p), before.y));
	}
	if (c.y < cells.y) {
		const float2 p = float2(c) + float2(0.0, 0.5);
		v.x = moved(0, c, p, float2(before.x, velocity_axis(velocity, 1, p)));
	}
	result[id.xy] = stop_at_walls(c, v);
}

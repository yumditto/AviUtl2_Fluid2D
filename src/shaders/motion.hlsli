// 流れを動かす力（上がる力・重さ・風・渦・乱流・力の場）の強さ
#ifndef MOTION_HLSLI
#define MOTION_HLSLI

// core/motion.h の Field と同じ並び
struct Field {
	float2 at;	   // 真ん中（px）
	float2 way;	   // 風の帯の、吹く向き
	float reach;   // 半径（px）。帯は、太さの半分
	float edge;	   // 縁から内側へ、薄くなる幅（px）
	float power;   // 渦巻きは、薄くならなければ縁で出る速さ、帯は中の速さ（px/秒）。押し出しは真ん中で膨らむ割合（1/秒。マイナスは引き寄せ）
	int kind;	   // 0なら、ない
};
static const int kPush = 2, kSwirl = 3, kBlow = 4;

// core/motion.h の Motion と同じ並び
cbuffer Motion : register(b2) {
	float2 lift;	 // 熱1のときの加速（px/秒²）
	float2 sink;	 // 煙の量1のときの加速
	float2 gust;	 // この回に、風が変わった分（px/秒）
	float swirl;	 // 渦を強める力（px/秒）
	float stir;		 // 乱流の加速（px/秒²）
	float2 pattern;	 // 乱流のいちばん大きい模様が、1px にいくつ並ぶか
	float2 center;	 // 模様の大きさを変えるときの中心（px）
	int2 repeat;	 // つながる端で、いくつ並ぶとつながるか。0なら、つながらない
	float pattern_time;
	float detail;	 // 半分ずつの大きさの模様を、いくつ重ねるか
	uint seed;
	float only_smoke;  // 煙の中だけを乱すなら1
	int pushing;	   // 煙と熱を押しのける場があるなら1
	float unused_motion;
	Field fields[4];
};

// 場の真ん中から p（画面の px）まで。つながる端では、近い方から測る。span は画面の大きさ（つながらない向きは0）
float2 from_field(Field field, float2 p, float2 span) {
	const float2 d = p - field.at;
	return field.kind == kBlow ? d : d - span * round(d / max(span, 1.0));
}
// 場の強さの割合。縁から外は0。away は、真ん中（帯は、帯の真ん中の線）からの距離
float field_mask(Field field, float away) { return 1.0 - smoothstep(field.reach - field.edge, field.reach, away); }
// 押し出しと引き寄せで、p が1秒にどれだけ膨らむか（マイナスは縮む）。k 番目の分
float field_growth(uint k, float2 p, float2 span) { return fields[k].kind == kPush ? fields[k].power * field_mask(fields[k], length(from_field(fields[k], p, span))) : 0.0; }
// 押し出しは、煙も熱もない新しい空気がわき出して、まわりを押しのける。time 秒後に残る煙と熱の割合
float field_keep(float2 p, float2 span, float time) {
	if (!pushing) return 1.0;
	float grown = 0.0;
	for (uint k = 0; k < 4; k++) grown += max(field_growth(k, p, span), 0.0);
	return exp(-grown * time);
}

#endif

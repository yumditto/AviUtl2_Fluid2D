// 流れを動かす力（上がる力・重さ・風・渦・乱流）の強さ
#ifndef MOTION_HLSLI
#define MOTION_HLSLI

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
	float2 unused_motion;
};
// 升目の角ごとの、回る速さ（x）と、乱流の模様（y）。eddy_cs が作る
Texture2D<float2> eddies : register(t12);

#endif

// 障害物があるとき、粗い段の升目の間の通りやすさを、細かい段から求める
#include "multigrid.hlsli"
Texture2D<int> parts : register(t2);  // 粗い段の、1つめと2つめのどちらに入るか（mg_part_cs が作る）

// 細かい段の辺1つを通る、4通りの組の通りやすさ
struct Crossing {
	float4 ease;   // 手前（左か上）の1つめ・2つめと、奥（右か下）の1つめ・2つめの間
	int4 from, to; // それぞれが、粗い段の1つめと2つめのどちらに入るか。入らなければ kNobody
};
// face は、細かい段の辺の番号。step は、辺をまたぐ向き
Crossing cross_at(int2 face, int2 step) {
	const bool x = step.x != 0;
	const int2 a = around(face - step), b = around(face);
	const bool out_a = any(a < 0), out_b = any(b >= size);	// 流れ出る端と壁の外
	const float4 here = x ? across_at(face) : down_at(face);
	// 粗い升目の真ん中から真ん中までには、この辺の手前と奥に、升目が半分ずつある。その間の辺がふさがっている側は、行き止まりなので数えない
	const float4 behind = x ? across_at(a) : down_at(a), ahead = x ? across_at(b + step) : down_at(b + step);
	const float2 inner_a = behind.xy + behind.zw, inner_b = ahead.xz + ahead.yw;
	float4 half_a = inner_a.xxyy > 0.0 ? 0.5 : 0.0, half_b = inner_b.xyxy > 0.0 ? 0.5 : 0.0;
	half_a = out_a ? half_b : half_a;
	half_b = out_b ? half_a : half_b;
	Crossing r;
	r.ease = here / (1.0 + here * (half_a + half_b));
	r.from = out_a ? int4(0, 0, kNobody, kNobody) : int2(parts[spot(a, 0)], kParts > 1 ? parts[spot(a, 1)] : kNobody).xxyy;
	r.to = out_b ? int4(0, kNobody, 0, kNobody) : int2(parts[spot(b, 0)], kParts > 1 ? parts[spot(b, 1)] : kNobody).xyxy;
	return r;
}

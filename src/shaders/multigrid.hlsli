// 圧力の式：まわりの4つとの差に share を掛けて足した物 = 右辺
// 流れ出る端では、辺の上で圧力が0。外側の升目に内側の逆の値があるとみなすので、端に接する数だけ係数が増える
// 壁では、外側の升目が内側と同じ値とみなすので、係数が減る。つながる端では、反対側の升目がとなりになる
// 障害物があるとき（F2D_SOLID）は、4つの差のそれぞれに、間の辺の通りやすさ（いちばん細かい段では、開いている割合）も掛ける
cbuffer Level : register(b0) {
	int2 size;	   // この段の升目の数
	uint color;	   // 市松模様の、どちらの升目を直すか
	float relax;   // いちばん粗い段で、行き過ぎさせる割合
	float2 share;  // 横と縦の重み（ふつうは1。升目を縮めた向きだけ、少し大きい）
	int2 low, high;	 // 端の扱い（左と上、右と下）。fluid.hlsli と同じ
	uint closed;   // 流れ出る端が1つもなければ1
	uint rounds;   // いちばん粗い段で、全部の升目を直す回数
};
static const int kOpen = 0, kWall = 1, kLoop = 2;

int2 around(int2 c) { return low == kLoop ? (c < 0 ? c + size : c >= size ? c - size : c) : c; }
#ifdef F2D_SOLID
// 細かい段は、升目1つに圧力を1つ置く。粗い段（F2D_SPLIT）は、壁で分かれた空気を別々に表すため、升目1つに2つまで置く。
// 1つにまとめると、壁の両側の圧力の差を表せず、細い壁を流れが抜ける。
// 少しでも通れる辺は、粗い段でもどこかに必ず残す（落とすと、そこだけで外とつながる空気の圧力が、解くほど膨らむ）。
// 2つめは、1つめの画像の右どなりに、2列空けて並べる。空けた所と画像の外は、いつも0
#ifdef F2D_SPLIT
static const int kParts = 2;
Texture2D<float4> across : register(t3);  // 左の辺の通りやすさ。左の升目の1つめ・2つめと、この升目の1つめ・2つめの間（1と1、1と2、2と1、2と2）
Texture2D<float4> down : register(t4);	  // 上の辺の通りやすさ。上の升目と、この升目の間
float4 across_at(int2 c) { return across[c]; }
float4 down_at(int2 c) { return down[c]; }
#else
static const int kParts = 1;
Texture2D<float2> open : register(t3);	// 升目の辺の、開いている割合（x は左の辺、y は上の辺）
float4 across_at(int2 c) { return float4(open[c].x, 0.0, 0.0, 0.0); }
float4 down_at(int2 c) { return float4(open[c].y, 0.0, 0.0, 0.0); }
#endif
static const int kNobody = -1;	// 4辺ともふさがっていて、粗い段のどこにも入らない

int2 spot(int2 c, int part) { return c + int2(part * (size.x + 2), 0); }
int2 coarse_spot(int2 c, int part) { return c + int2(part * ((size.x >> 1) + 2), 0); }
// 升目 c の空気と、左の1つめ・2つめ、右の1つめ・2つめの空気の間の通りやすさ
float4 beside(int2 c, int part) {
	const float4 a = across_at(c), b = across_at(c + int2(1, 0));
	return part == 0 ? float4(a.xz, b.xy) : float4(a.yw, b.zw);
}
// 上と下も同じ
float4 above(int2 c, int part) {
	const float4 a = down_at(c), b = down_at(c + int2(0, 1));
	return part == 0 ? float4(a.xz, b.xy) : float4(a.yw, b.zw);
}
// 左・右・上・下の辺に掛ける数。流れ出る端では、外側に内側の逆の値があるとみなすので2倍、壁では0
float4 at_border(int2 c) {
	const int4 border = int4(low, high).xzyw;
	const bool4 there = int4(c, c).xzyw == int4(0, size.x - 1, 0, size.y - 1);
	return there && border != kLoop ? (border == kOpen ? 2.0 : 0.0) : 1.0;
}
// 差に掛ける数の合計
float open_weight(int2 c, int part) {
	const float4 border = at_border(c);
	return share.x * dot(beside(c, part), border.xxyy) + share.y * dot(above(c, part), border.zzww);
}
// 4辺ともふさがった所には、圧力を置かない
bool blocked(int2 c, int part) { return open_weight(c, part) == 0.0; }
float weight(int2 c, int part) {
	const float w = open_weight(c, part);
	return w == 0.0 ? 1e30 : w;
}
#define PAIR(image, c) image[spot(around(c), 0)], image[spot(around(c), kParts - 1)]
#define NEIGHBORS(image, c, part)                                                                      \
	(share.x * dot(beside(c, part), float4(PAIR(image, (c) - int2(1, 0)), PAIR(image, (c) + int2(1, 0)))) + \
	 share.y * dot(above(c, part), float4(PAIR(image, (c) - int2(0, 1)), PAIR(image, (c) + int2(0, 1)))))
#else
static const int kParts = 1;
int2 spot(int2 c, int part) { return c; }
int2 coarse_spot(int2 c, int part) { return c; }
bool blocked(int2 c, int part) { return false; }
float2 extra(int2 border) { return border == kOpen ? 1.0 : border == kWall ? -1.0 : 0.0; }
float weight(int2 c, int part) {
	const float w = dot(share, 2.0 + (c == 0 ? extra(low) : 0.0) + (c == size - 1 ? extra(high) : 0.0));
	return max(w, 1e-6);  // 壁に囲まれた升目が1つだけのとき
}
// まわりの4つの、重みを付けた合計。範囲の外を読むと0（Direct3D の決まり）
#define NEIGHBORS(image, c, part)                                                               \
	(share.x * (image[around((c) - int2(1, 0))] + image[around((c) + int2(1, 0))]) + \
	 share.y * (image[around((c) - int2(0, 1))] + image[around((c) + int2(0, 1))]))
#endif

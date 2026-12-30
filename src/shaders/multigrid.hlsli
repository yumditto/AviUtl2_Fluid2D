// 圧力の式：まわりの4つとの差に share を掛けて足した物 = 右辺
// 流れ出る端では、辺の上で圧力が0。外側の升目に内側の逆の値があるとみなすので、端に接する数だけ係数が増える
// 壁では、外側の升目が内側と同じ値とみなすので、係数が減る。つながる端では、反対側の升目がとなりになる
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
float2 extra(int2 border) { return border == kOpen ? 1.0 : border == kWall ? -1.0 : 0.0; }
float weight(int2 c) {
	const float w = dot(share, 2.0 + (c == 0 ? extra(low) : 0.0) + (c == size - 1 ? extra(high) : 0.0));
	return max(w, 1e-6);  // 壁に囲まれた升目が1つだけのとき
}
// まわりの4つの、重みを付けた合計。範囲の外を読むと0（Direct3D の決まり）
#define NEIGHBORS(image, c)                                                                     \
	(share.x * (image[around((c) - int2(1, 0))] + image[around((c) + int2(1, 0))]) + \
	 share.y * (image[around((c) - int2(0, 1))] + image[around((c) + int2(0, 1))]))

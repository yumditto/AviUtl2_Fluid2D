// 1フレームの状態から、画面を8×8に分けた場所ごとに、流速・熱・煙の短い値を1つずつ作る。どこかが1ビットでも違えば、まず同じにならない
// F2D_THINGS を付けて作る物は、状態の代わりに、計算に使った升目の辺・発生源の絵・障害物の絵を見る
// 画素ごとの値の和なので、GPUがどの順番で動いても同じ答えになる
#ifdef F2D_THINGS
Texture2D<float2> open : register(t3);
Texture2D<float4> pictures[4] : register(t4);
Texture2D<float> shapes[4] : register(t8);
static const uint kFirst = 3;  // 何種類目から書くか
#else
Texture2D<float2> velocity : register(t0);
Texture2D<float2> heat : register(t1);
Texture2D<float4> smoke : register(t2);
Texture2D<float4> tint : register(t3);	// ないときは0が読まれる
static const uint kFirst = 0;
#endif
RWByteAddressBuffer result : register(u0);
cbuffer Range : register(b2) { uint2 groups; };	 // 呼ぶ組の数。どの画像も入る、いちばん大きい範囲

static const uint kAcross = 8;	// 画面を横と縦にいくつに分けるか
groupshared uint3 parts[64];

uint mix(uint h, uint v) {
	h = (h ^ v) * 0x9e3779b1u;
	return h ^ (h >> 15);
}
uint mix(uint h, float2 v) { return mix(mix(h, asuint(v.x)), asuint(v.y)); }
uint mix(uint h, float4 v) { return mix(mix(h, v.xy), v.zw); }

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID, uint3 group : SV_GroupID, uint index : SV_GroupIndex) {
	// 画像の外は0が読まれる
	const uint h = mix(mix(1u, id.x), id.y);
#ifdef F2D_THINGS
	uint3 v = uint3(mix(h, open[id.xy]), h, h);
	[unroll] for (uint k = 0; k < 4; k++) {
		v.y = mix(v.y, pictures[k][id.xy]);
		v.z = mix(v.z, asuint(shapes[k][id.xy]));
	}
#else
	const uint3 v = uint3(mix(h, velocity[id.xy]), mix(h, heat[id.xy]), mix(mix(h, smoke[id.xy]), tint[id.xy]));
#endif
	parts[index] = v;
	GroupMemoryBarrierWithGroupSync();
	if (index != 0) return;
	uint3 sum = 0;
	for (uint i = 0; i < 64; i++) sum += parts[i];
	const uint2 place = group.xy * kAcross / groups;
	const uint at = ((kFirst * kAcross + place.y) * kAcross + place.x) * 4, next = kAcross * kAcross * 4;
	uint before;
	result.InterlockedAdd(at, sum.x, before);
	result.InterlockedAdd(at + next, sum.y, before);
	result.InterlockedAdd(at + next * 2, sum.z, before);
}

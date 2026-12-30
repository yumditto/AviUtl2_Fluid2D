// 1フレームの状態の全部の値から、64bitの短い値を作る。1ビットでも違えば、まず同じにならない
// 升目ごとの値の和なので、GPUがどの順番で動いても同じ答えになる
Texture2D<float2> velocity : register(t0);
Texture2D<float2> heat : register(t1);
Texture2D<float4> smoke : register(t2);
Texture2D<float4> tint : register(t3);	// ないときは0が読まれる
RWByteAddressBuffer result : register(u0);

groupshared uint2 parts[64];

uint2 mix(uint2 h, uint v) {
	h = (h ^ v) * uint2(0x9e3779b1u, 0x85ebca77u);
	return h ^ (h >> 15);
}
uint2 mix(uint2 h, uint4 v) { return mix(mix(mix(mix(h, v.x), v.y), v.z), v.w); }

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID, uint index : SV_GroupIndex) {
	// 画像の外は0が読まれる。どの画像も入る、いちばん大きい範囲を呼ぶ側で覆う
	uint2 h = mix(mix(uint2(1u, 2u), id.x), id.y);
	h = mix(h, asuint(float4(velocity[id.xy], heat[id.xy])));
	parts[index] = mix(mix(h, asuint(smoke[id.xy])), asuint(tint[id.xy]));
	GroupMemoryBarrierWithGroupSync();
	if (index != 0) return;
	uint2 sum = 0;
	for (uint i = 0; i < 64; i++) sum += parts[i];
	uint before;
	result.InterlockedAdd(0, sum.x, before);
	result.InterlockedAdd(4, sum.y, before);
}

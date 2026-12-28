// 前の値に1を足す（S0：自前のテクスチャが次のフレームまで残るかを見る）
RWTexture2D<float> value : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	value[id.xy] = value[id.xy] + 1.0;
}

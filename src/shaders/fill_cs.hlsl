// 単色で塗る（S0：画面と同じ大きさの単色の絵）
cbuffer Params : register(b0) {
	float4 color;  // 乗算済みアルファ
	uint2 size;
	uint2 unused;
};
RWTexture2D<float4> target : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (id.x < size.x && id.y < size.y) target[id.xy] = color;
}

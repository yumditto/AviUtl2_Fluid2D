// 絵の大きさを変えながら、ぼかす。横と縦を1回ずつ動かす
cbuffer Resample : register(b0) {
	int2 axis;	  // 横なら (1, 0)、縦なら (0, 1)
	int2 count;	  // 書く画像の大きさ
	float start;  // 書く画像の最初の画素の真ん中が、読む画像の端から何画素目か
	float pitch;  // 書く画像の1画素が、読む画像の何画素分か
	float reach;  // 混ぜる幅の半分（読む画像の画素の数。1以上）
	int pick;	  // 読んだ値を、0=そのまま、1=アルファだけ、2=輝度だけ、3=0〜1に収める
	int stride;	  // 何画素ごとに読むか
	int3 unused_resample;
};
Texture2D<float4> image : register(t0);	 // 乗算済みアルファ
RWTexture2D<float4> result : register(u0);

float4 value(int2 i) {
	const float4 v = image[i];	// 外は0
	if (pick == 0) return v;
	if (pick == 1) return float4(saturate(v.a), 0.0, 0.0, 0.0);
	if (pick == 2) return float4(saturate(dot(v.rgb, float3(0.299, 0.587, 0.114))), 0.0, 0.0, 0.0);
	return saturate(v);
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(int2(id.xy) >= count)) return;
	const int2 other = int2(id.xy) * (1 - axis);
	const float middle = start + pitch * float(dot(int2(id.xy), axis));
	const int first = int(floor(middle - reach)), last = int(ceil(middle + reach));
	float4 sum = 0.0;
	float weights = 0.0;
	for (int i = first; i <= last; i += stride) {
		const float w = saturate(1.0 - abs(float(i) + 0.5 - middle) / reach);  // 真ん中ほど重い（2回重ねた平均と同じ）
		weights += w;
		if (w > 0.0) sum += w * value(other + axis * i);
	}
	result[id.xy] = sum / max(weights, 1e-6);
}

// 升目ごとの、絵の濃さ（0〜1）。溶ける力や重さ、「煙の中だけ」の乱れを、絵のある所に掛けるために使う
#include "sheet.hlsli"
Texture2D<float4> warp : register(t1);
Texture2D<float4> shape : register(t4);	 // 画面での大きさに合わせて縮めた絵（sim/pictures.h の Stamp）
RWTexture2D<float> result : register(u0);

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(int2(id.xy) >= cells)) return;
	uint2 count;
	warp.GetDimensions(count.x, count.y);
	const float2 p = to_screen(float2(id.xy) + 0.5);
	const float4 w = warp_near(warp, p, int2(count));
	const float left = 1.0 - saturate(w.z);
	if (all(sheet_half == 0.0)) {
		result[id.xy] = left;
		return;
	}
	float2 home = p + w.xy - sheet_at;
	const float2 around = around_px();
	home -= around * round(home / max(around, 1.0));
	home = float2(home.x * sheet_way.x + home.y * sheet_way.y, home.y * sheet_way.x - home.x * sheet_way.y);
	shape.GetDimensions(count.x, count.y);
	const float2 at = (home / (2.0 * sheet_half) + 0.5) * float2(count) - 0.5;
	float v = 0.0;
	if (all(at > -1.0) && all(at < float2(count))) {
		const int2 i = int2(floor(at));
		v = blend(float4(shape[i].x, shape[i + int2(1, 0)].x, shape[i + int2(0, 1)].x, shape[i + 1].x), at - floor(at));
	}
	result[id.xy] = saturate(v) * left;
}

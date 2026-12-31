// 縦か横の1つの向きに、なめらかに広げる（粘りと広がり）。縦と横の2回で、広がりの式の答えになる
// F2D_FLOW を付けると流速、付けないと煙・色・熱を広げる
#include "solids.hlsli"

// core/motion.h の Blur と同じ並び
cbuffer Blur : register(b2) {
	int2 way;	 // 広げる向き
	int radius;	 // 何個先まで混ぜるか
	int unused_blur;
	float4 weights[17];	 // n 個先の割合（両側で同じ）
};
Texture2D<float4> image : register(t0);
RWTexture2D<float4> result : register(u0);

float weight(int n) { return weights[uint(n) >> 2][uint(n) & 3]; }
// つながる端で、何画面分でも出た番号を戻す
int2 wrapped(int2 i, int2 count) { return i - count * int2(floor(float2(i) / float2(count))); }

#ifdef F2D_FLOW
// 流れ出る端と壁の外は、縁の値が続く
float2 flow_at(int2 i) {
	const int2 a = low == kLoop ? wrapped(i, cells) : clamp(i, 0, cells - int2(0, 1)), b = low == kLoop ? a : clamp(i, 0, cells - int2(1, 0));
	return float2(image[a].x, image[b].y);
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(int2(id.xy) > cells)) return;
	const int2 c = face(int2(id.xy));
	float2 sum = flow_at(c) * weight(0);
	[loop] for (int n = 1; n <= radius; n++) sum += (flow_at(c - way * n) + flow_at(c + way * n)) * weight(n);
	result[id.xy] = float4(stop_at_walls(c, sum), 0.0, 0.0);
}
#else
// a の画素から、となりの b の画素へ、障害物にふさがれずに行けるか
bool passes(int2 a, int2 b, float2 scale) {
#ifdef F2D_SOLID
	const int2 from = int2(floor((float2(min(a, b)) + 0.5) * scale)), to = int2(floor((float2(max(a, b)) + 0.5) * scale));
	if (all(from == to)) return true;
	const float2 part = min(open[from + way], open[to]);  // 間の辺（画素が升目より大きいときは2つ）
	return dot(part, float2(way)) > 0.02;
#else
	return true;
#endif
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	uint2 count;
	result.GetDimensions(count.x, count.y);
	if (any(id.xy >= count)) return;
	const int2 c = int2(id.xy);
	const float2 scale = float2(cells) / float2(count);
	const float4 middle = image[c];
	float4 sum = middle * weight(0);
	[loop] for (int side = -1; side <= 1; side += 2) {
		// 障害物に当たったら、その先は、当たる前の値が続くとみなす（障害物へは広がらない）
		float4 v = middle;
		int2 at = c;
		bool shut = false;
		[loop] for (int n = 1; n <= radius; n++) {
			const int2 raw = c + way * (side * n), next = low == kLoop ? wrapped(raw, int2(count)) : border(raw, int2(count));
			shut = shut || !(abs(dot(next - at, 1)) > 1 || passes(at, next, scale));
			if (!shut) v = image[next];
			at = next;
			sum += v * weight(n);
		}
	}
	result[id.xy] = sum;
}
#endif

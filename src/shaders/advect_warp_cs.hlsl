// 絵の曲がり方を、流れに乗せて進める。絵が動くときは、まだ大きくずれていない所だけを、絵と一緒に動かす
#include "sheet.hlsli"
#include "motion.hlsli"
#include "solids.hlsli"
Texture2D<float2> velocity : register(t0);
Texture2D<float4> warp : register(t1);
RWTexture2D<float4> result : register(u0);

// 位置 p の物が、絵と一緒に動く割合。元の位置から離れるほど小さい（流れた物は、その場に残る）
float follows(float2 p, int2 count) {
	static const float kHold = 80.0;  // これだけずれると、半分になる（px）
	const float2 away = warp_near(warp, p, count).xy / kHold;
	const float far = dot(away, away);
	return 1.0 / (1.0 + far * far);
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	uint2 count;
	warp.GetDimensions(count.x, count.y);
	if (any(id.xy >= count)) return;
	const float2 c = (float2(id.xy) + 0.5) * (float2(cells) / float2(count)), p = to_screen(c);
	float2 from = p;
	[branch] if (flow_time > 0.0) from += way_to(c, travel(velocity, c, -flow_time, near_solid(c))) * cell;
	[branch] if (sheet_flags & kMoving) {
		// 動かす前の位置を、くり返しで求める。飛び移ったときは、全部を一緒に動かす
		float2 at = from + apply(carry_back, from);
		if (!(sheet_flags & kLeap))
			[loop] for (int i = 0; i < 4; i++) at = from - follows(at, int2(count)) * apply(carry, at);
		from = at;
	}
	const float4 old = warp_at(warp, from, int2(count));
	const float2 home = from + old.xy;
	const float lost = 1.0 - (1.0 - saturate(old.z)) * field_keep(p, around_px(), flow_time);
	const float2 d = (from - p) + old.xy + (sheet_flags & kMoving ? apply(carry, home) : 0.0);
	float wide = old.w + sheet_spread;
	[flatten] if (sheet_flags & kMoving) wide *= abs((1.0 + carry[0].x) * (1.0 + carry[1].y) - carry[0].y * carry[1].x);	 // 絵の大きさが変わった分
	result[id.xy] = finite(float4(d, lost, wide));
}

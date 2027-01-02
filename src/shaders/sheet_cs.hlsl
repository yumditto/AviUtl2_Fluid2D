// 「流体化」した絵を描く。画素ごとに元の位置（home_cs）を調べて、今のフレームの絵をそこから読む
#include "fluid.hlsli"
cbuffer Cloth : register(b2) {
	float4 to_picture[2];  // 画面の位置（px）を、絵の画素の位置にする（2行）
	float2 middle;		   // 絵の真ん中（画面の px）
	uint2 screen;		   // 画面の大きさ
	uint2 pixels;		   // 絵の画素の数
	float restore;		   // 復元度（1 = 100%）
	float left;			   // 薄くなる時間で、残った割合
	uint kind;			   // 0=結果、1=流れマップ
	uint goes_on;		   // 絵の外を、縁の色の続きにするなら1。0なら透明
	uint levels;		   // picture の、縮めた絵の段の数（1段ごとに半分）
	float unused_cloth;
};
Texture2D<float4> home : register(t0);	 // home_cs の結果
Texture2D<float4> picture : register(t2);  // 乗算済みアルファ。段ごとに半分に縮めた絵も持つ
RWTexture2D<float4> target : register(u0);

static const int kMost = 6;	 // 1画素の中で、縦と横に何回まで読むか

float4 texel_of(int2 i) {
	const int2 last = int2(pixels) - 1;
	if (goes_on == 0 && (any(i < 0) || any(i > last))) return 0.0;
	return picture[clamp(i, 0, last)];
}
float4 smooth(float2 at) {
	at -= 0.5;
	const int2 i = int2(floor(at));
	const float2 f = at - float2(i);
	return lerp(lerp(texel_of(i), texel_of(i + int2(1, 0)), f.x), lerp(texel_of(i + int2(0, 1)), texel_of(i + 1), f.x), f.y);
}
// level 段だけ縮めた絵を、元の絵の位置 at で読む
float4 small(float2 at, int level) {
	const int2 size = max(int2(pixels) >> level, 1);
	at = at * (float2(size) / float2(pixels)) - 0.5;
	const int2 i = int2(floor(at));
	const float2 f = at - float2(i);
	float4 v[4];
	[unroll] for (int k = 0; k < 4; k++) {
		const int2 j = i + int2(k & 1, k >> 1);
		v[k] = goes_on == 0 && (any(j < 0) || any(j >= size)) ? 0.0 : picture.Load(int3(clamp(j, 0, size - 1), level));
	}
	return lerp(lerp(v[0], v[1], f.x), lerp(v[2], v[3], f.x), f.y);
}
// at のまわりを、散らばりの2乗が wide（絵の px²。縦と横）の範囲でならした色
float4 around(float2 at, float2 wide) {
	// 3×3 か所を 1:2:1 で混ぜる。間隔と同じ大きさまで縮めた絵を読むと、散らばりの2乗は、間隔の2乗の 3/4 になる
	const float2 gap = sqrt(wide / 0.75);
	const float level = clamp(log2(max(max(gap.x, gap.y), 1.0)), 0.0, float(levels - 1));
	const int near_level = int(level), far_level = min(near_level + 1, int(levels) - 1);
	float4 sum = 0.0;
	[loop] for (int k = 0; k < 9; k++) {
		const int2 o = int2(k % 3u, k / 3u) - 1;
		const float2 p = at + gap * float2(o);
		sum += lerp(small(p, near_level), small(p, far_level), frac(level)) * ((o.x == 0 ? 0.5 : 0.25) * (o.y == 0 ? 0.5 : 0.25));
	}
	return sum;
}
// まわりの16個を3次で混ぜる。まわりの4つの値は超えない
float4 sharp(float2 at) {
	at -= 0.5;
	const int2 i = int2(floor(at));
	const float2 f = at - float2(i);
	const float4x2 w = transpose(float2x4(f.x * (-0.5 + f.x * (1.0 - 0.5 * f.x)), 1.0 + f.x * f.x * (1.5 * f.x - 2.5), f.x * (0.5 + f.x * (2.0 - 1.5 * f.x)), f.x * f.x * (0.5 * f.x - 0.5),
										  f.y * (-0.5 + f.y * (1.0 - 0.5 * f.y)), 1.0 + f.y * f.y * (1.5 * f.y - 2.5), f.y * (0.5 + f.y * (2.0 - 1.5 * f.y)), f.y * f.y * (0.5 * f.y - 0.5)));
	float4 sum = 0.0, least = 1e30, most = -1e30;
	[unroll] for (int y = 0; y < 4; y++)
		[unroll] for (int x = 0; x < 4; x++) {
			const float4 v = texel_of(i + int2(x, y) - 1);
			sum += v * (w[x].x * w[y].y);
			if (x >= 1 && x <= 2 && y >= 1 && y <= 2) least = min(least, v), most = max(most, v);
		}
	return clamp(sum, least, most);
}

float2 on_picture(float2 p) {
	const float2 span = around_px();
	p -= span * round((p - middle) / max(span, 1.0));  // つながる端では、絵も、つながった先にある
	return float2(dot(to_picture[0].xyz, float3(p, 1.0)), dot(to_picture[1].xyz, float3(p, 1.0)));
}

[numthreads(8, 8, 1)]
void csmain(uint3 id : SV_DispatchThreadID) {
	if (any(id.xy >= screen)) return;
	const int2 c = int2(id.xy);
	// 画素の4つの角にある物の、元の位置。復元度100%なら、ちょうど今の所
	float2 h[4];
	float gone = 0.0, wide = 0.0;
	[unroll] for (int k = 0; k < 4; k++) {
		const int2 corner = c + int2(k & 1, k >> 1);
		const float4 v = home[corner];
		h[k] = restore >= 1.0 ? float2(corner) : lerp(v.xy, float2(corner), restore);
		gone += 0.25 * v.z;
		wide += 0.25 * v.w;
	}
	wide *= (1.0 - restore) * (1.0 - restore);
	const float stays = lerp(left * (1.0 - saturate(gone)), 1.0, restore);
	if (kind == 1) {
		// 元の位置を、横は赤、縦は緑にする。64px ごとの線が、曲がり方を見せる
		const float2 p = 0.25 * (h[0] + h[1] + h[2] + h[3]), away = abs(p / 64.0 - round(p / 64.0)) * 64.0;
		const float apart = max(length(h[1] - h[0]), length(h[2] - h[0]));
		const float ink = saturate((1.0 - min(away.x, away.y)) / max(apart, 1.0) + 0.5) * saturate(8.0 / max(apart + sqrt(wide), 1.0));
		const float2 part = saturate(p / float2(screen));
		target[id.xy] = float4(lerp(float3(part, 0.35), 1.0, ink * 0.7) * stays, stays);
		return;
	}
	// 画素が元の絵のどれだけの範囲に当たるかを見て、読む回数を決める
	const float2 q0 = float2(dot(to_picture[0].xy, h[1] - h[0]), dot(to_picture[1].xy, h[1] - h[0])), q1 = float2(dot(to_picture[0].xy, h[3] - h[2]), dot(to_picture[1].xy, h[3] - h[2]));
	const float2 q2 = float2(dot(to_picture[0].xy, h[2] - h[0]), dot(to_picture[1].xy, h[2] - h[0])), q3 = float2(dot(to_picture[0].xy, h[3] - h[1]), dot(to_picture[1].xy, h[3] - h[1]));
	const int nx = clamp(int(ceil(max(length(q0), length(q1)) - 0.25)), 1, kMost), ny = clamp(int(ceil(max(length(q2), length(q3)) - 0.25)), 1, kMost);
	const float2 middle_at = on_picture(0.25 * (h[0] + h[1] + h[2] + h[3]));
	// 細かく混ざって、元の絵の広い範囲から来ている所は、その範囲をならした色にする。画素が当たる範囲も足す
	const float2 scale2 = float2(dot(to_picture[0].xy, to_picture[0].xy), dot(to_picture[1].xy, to_picture[1].xy)), mixed = wide * scale2;
	const float soft = smoothstep(0.15, 1.0, max(mixed.x, mixed.y));
	float4 sum = 0.0;
	[branch] if (soft < 1.0) {
		[branch] if (nx == 1 && ny == 1) sum = sharp(middle_at);
		else {
			[loop] for (int y = 0; y < ny; y++)
				[loop] for (int x = 0; x < nx; x++) sum += smooth(on_picture(blend(h[0], h[1], h[2], h[3], (float2(x, y) + 0.5) / float2(nx, ny))));
			sum /= float(nx * ny);
		}
	}
	[branch] if (soft > 0.0) {
		const float2 across = max(abs(q0), abs(q1)), down = max(abs(q2), abs(q3));
		sum = lerp(sum, around(middle_at, mixed + (across * across + down * down) / 12.0), soft);
	}
	target[id.xy] = finite(sum * stays);
}

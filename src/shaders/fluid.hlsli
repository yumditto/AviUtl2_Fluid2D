// 流れの計算で共通の定数と、流速の読み方
// - 位置は「升目の数」で表す。升目 (i, j) は [i, i+1]×[j, j+1] の範囲。下がプラス
// - 流速は px/秒。x は升目の左の辺、y は上の辺の値なので、画像は升目より縦横1つ多い
#ifndef FLUID_HLSLI
#define FLUID_HLSLI

cbuffer Step : register(b0) {
	int2 cells;			// 升目の数
	float2 cell;		// 升目1つの大きさ（px）
	float2 origin;		// 画面の左上が、升目のどこにあるか
	float2 texel;		// 煙の画像の1画素の大きさ（px）
	int2 low, high;		// 端の扱い（左と上、右と下）
	float2 slope;		// 圧力の差に掛ける数（ふつうは1。升目を縮めた向きだけ、少し大きい）
	float size;			// 升目の大きさの、頼まれた値（px）
	float dt;			// 1回の時間（秒）
	float2 wind;		// 風（px/秒）。計算の範囲の外の空気の速さ
	float heat_keep;	// 残す熱の割合（冷める）
	float smoke_keep;	// 残す煙の割合（消える）
	float flow_keep;	// 残す流れの割合（止まる）。風には掛けない
	float3 unused_step;
};

static const int kOpen = 0, kWall = 1, kLoop = 2;	// 端の扱い：流れ出る、壁、反対側へつながる
static const float kMaxSpeed = 20000.0;	 // 流速の上限（px/秒）
static const float kMaxAmount = 100.0;	 // 熱と煙の上限

// NaN と無限大を0にする（fxc の最適化で消えないように、ビットで見る）
float4 finite(float4 v) { return (asuint(v) & 0x7f800000u) == 0x7f800000u ? 0.0 : v; }
float2 finite(float2 v) { return finite(v.xyxy).xy; }

// まわりの4つ（左上・右上・左下・右下）を混ぜる
float2 blend(float2 a, float2 b, float2 c, float2 d, float2 f) { return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y); }
float blend(float4 v, float2 f) {
	const float2 h = lerp(v.xz, v.yw, f.x);
	return lerp(h.x, h.y, f.y);
}

// つながる端で、範囲を1画面分まで出た番号を戻す
int2 around(int2 i, int2 count) { return low == kLoop ? (i < 0 ? i + count : i >= count ? i - count : i) : i; }
// 升目か画素の番号を、端の扱いに合わせて直す。壁の外は縁の値が続く。流れ出る端の外はそのまま（読むと0）
int2 border(int2 i, int2 count) {
	i = around(i, count);
	i = low == kWall ? max(i, 0) : i;
	return high == kWall ? min(i, count - 1) : i;
}
// 位置を、端の扱いに合わせて直す。壁より先へは行けない
float2 inside(float2 p) {
	const float2 count = float2(cells);
	p = low == kLoop ? p - count * floor(p / count) : p;
	p = low == kWall ? max(p, 0.0) : p;
	return high == kWall ? min(p, count) : p;
}
// a から b への、近い方の道のり。つながる端では、端をまたぐ方が近いことがある
float2 way_to(float2 a, float2 b) {
	const float2 count = float2(cells), d = b - a;
	return low == kLoop ? d - count * round(d / count) : d;
}
// 升目の位置 p を、画面の左上からの px にする
float2 to_screen(float2 p) { return (p - origin) * cell; }
// つながる端で、1周する長さ（px）。つながらない向きは0
float2 around_px() { return low == kLoop ? float2(cells) * cell : 0.0; }
// 辺の番号。つながる端では、いちばん右（下）の辺は、いちばん左（上）と同じ物
int2 face(int2 c) { return low == kLoop && c == cells ? 0 : c; }
// 壁の上の辺を、横切る流速は0
float2 stop_at_walls(int2 c, float2 v) { return (low == kWall && c == 0) || (high == kWall && c == cells) ? 0.0 : v; }

// axis（0=x、1=y）の流速の、位置 p のまわりの4つ。流れ出る端と壁の外は、縁の値が続く
float4 velocity_around(Texture2D<float2> image, uint axis, float2 p, out float2 f) {
	const int2 last = cells - int2(axis == 0 ? 0 : 1, axis == 0 ? 1 : 0);
	p -= axis == 0 ? float2(0.0, 0.5) : float2(0.5, 0.0);
	p = low == kLoop ? p : clamp(p, 0.0, float2(last));
	int2 i = low == kLoop ? int2(floor(p)) : min(int2(p), last - 1);
	f = p - float2(i);
	const int2 j = around(i + 1, cells);
	i = around(i, cells);
	return float4(image[i][axis], image[int2(j.x, i.y)][axis], image[int2(i.x, j.y)][axis], image[j][axis]);
}
float velocity_axis(Texture2D<float2> image, uint axis, float2 p) {
	float2 f;
	const float4 v = velocity_around(image, axis, p, f);
	return blend(v, f);
}
float2 velocity_at(Texture2D<float2> image, float2 p) { return float2(velocity_axis(image, 0, p), velocity_axis(image, 1, p)); }

// p から流れてきた空気の流速（axis の向き）。計算の範囲の外の空気は風と同じ速さなので、外から来たら、風にする（1升目の間で移る）
// 縁の値が続くとみなすと、入ってくる流れが弱まらず、画面全体の流れがどこまでも速くなる
float4 or_wind(uint axis, float4 v, float2 p) {
	const float2 away = abs(p - clamp(p, 0.0, float2(cells)));
	return wind[axis] + (v - wind[axis]) * saturate(1.0 - max(away.x, away.y));
}

// 流れに乗って time 秒進んだ位置（マイナスなら戻った位置）。途中の流速を1回見る（2次）
float2 trace(Texture2D<float2> image, float2 p, float time) {
	const float2 k = time / cell;
	const float2 middle = inside(p + velocity_at(image, p) * (0.5 * k));
	return inside(p + velocity_at(image, middle) * k);
}
// 細かい波を除いた、なめらかな流速（gentle_cs が作る。升目の真ん中の値）
Texture2D<float2> gentle : register(t12);
float2 gentle_at(float2 p) {
	p -= 0.5;
	p = low == kLoop ? p : clamp(p, 0.0, float2(cells - 1));
	const int2 i = int2(floor(p)), a = around(i, cells), b = low == kLoop ? around(i + 1, cells) : min(i + 1, cells - 1);
	return blend(gentle[a], gentle[int2(b.x, a.y)], gentle[int2(a.x, b.y)], gentle[b], p - float2(i));
}
// trace と同じことを、まわりの流れと一緒に動く所から見て求める。細かい渦や波は、まわりの流れに乗って動く。速く流れる所では、
// 止まった所から見た途中の位置で、波の別の所を読んでしまう（波が育って、煙の縁がくしの歯のようになった）
// なめらかな流れで大きく戻ってから、残りの細かい流れの分だけ戻る。1回に升目半分より遅い所では、trace と同じ（重くしないため）
float2 drift(Texture2D<float2> image, float2 p, float time) {
	const float2 k = time / cell, near_way = velocity_at(image, p) * k;
	const float along = smoothstep(0.5, 1.0, length(near_way));	 // どれだけ、流れと一緒に動くか。急に切り替えると、わずかな差が広がる
	float2 end;
	[branch] if (along <= 0.0) end = p + velocity_at(image, inside(p + near_way * 0.5)) * k;
	else {
		const float2 slow = gentle_at(inside(p + gentle_at(p) * 0.5 * k)) * along * k;
		const float2 from = time < 0.0 ? inside(p + slow) : p;
		const float2 middle = inside(from + (velocity_at(image, from) - gentle_at(from) * along) * 0.5 * k);
		end = from + (velocity_at(image, middle) - gentle_at(middle) * along) * k + (time < 0.0 ? 0.0 : slow);
	}
	return inside(end);
}

#endif

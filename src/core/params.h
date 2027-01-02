// 流れの計算に効く値。これが同じなら、同じフレームは同じ結果になる（見た目だけの値は入れない）
// 位置と長さは画面の px（右と下がプラス、原点は画面の真ん中）。角度は度（0が右、90が下）
#pragma once
#include <array>
#include <cstdint>

namespace f2d {

constexpr int kMaxSources = 4;
constexpr int kMaxObstacles = 4;
constexpr int kMaxForces = 4;

// 画面の端の扱い（シェーダーの low・high と同じ値）
enum class Border { Open = 0, Wall = 1, Loop = 2 };	 // 流れ出る、壁、反対側へつながる
struct Borders {
	Border left = Border::Open, top = Border::Open, right = Border::Open, bottom = Border::Open;

	bool operator==(const Borders&) const = default;
};

// 流れの始めから終わりまで変わらない値
struct SimSetup {
	int width = 1920, height = 1080;  // 画面
	int rate = 60, scale = 1;		  // フレームレート = rate / scale
	double cell = 2.0;				  // 流速の升目1つの大きさ（px）。計算解像度 1/2 なら 2
	double texel = 1.0;				  // 煙の画像の1画素の大きさ（px）。色の解像度 等倍 なら 1
	int substeps = 0;				  // 1フレームを何回に分けるか。0は自動
	double preroll = 1.0;			  // 始まる前に計算しておく秒数
	Borders borders;
	bool tint = false;				  // 絵の色を使う発生源があるか（煙の色の画像を、状態に足す）
	bool solid = false;				  // 障害物があるか（どれかのフレームにあれば true）
	bool fine = false;				  // 「計算の質」が「高品質」か
	bool map = false;				  // 「流体化」か（煙の代わりに、絵の曲がり方を持つ。core/sheet.h）
	bool dye = false;				  // 「流体化」の「絵を出し続ける」か（絵の色を、煙のように流す）。map とは、どちらか一方だけ
	int begin = 0;					  // 「流体化」で、絵が動き始めるフレーム。これより前は、元の絵のまま

	bool sheet() const { return map || dye; }  // 「流体化」か
	bool operator==(const SimSetup&) const = default;
};

enum class SourceKind { None = 0, Point, Line, Ring, Box, Edge, Layer };  // sources.hlsli と同じ値
enum class Edge { Bottom = 0, Top, Left, Right };
enum class Timing { Always = 0, Once, Interval };  // 出し続ける、最初だけ、一定間隔
enum class Channel { Alpha = 0, Luma, Color };	  // 絵の、どの値を使うか

// 発生源。フレームごとに持つので、float で小さくする
struct SourceParams {
	SourceKind kind = SourceKind::None;
	Edge edge = Edge::Bottom;		 // Edge だけ
	Timing timing = Timing::Always;
	Channel channel = Channel::Alpha;  // Layer だけ
	uint64_t picture = 0;			   // Layer の絵の番号（中身で決まる。sim/pictures.h）。0なら、絵がない
	int body = 0;					   // どの物か。変わったら、前のフレームから動いたとはみなさない
	float x = 0.0f, y = 300.0f;
	float x2 = 200.0f, y2 = 300.0f;	 // Line の終点
	float size = 40.0f;				 // 直径。Line は太さ
	float width = 200.0f, height = 40.0f, angle = 0.0f;	 // Box だけ。Layer では、幅と高さは拡大率（1 = 等倍。マイナスは裏返し）
	float blur = 20.0f;
	float smoke = 1.0f, heat = 1.0f;  // 1 = 100%
	float speed = 60.0f;			  // 勢い（px/秒）
	float direction = -90.0f;		  // 勢いの向き
	float radial = 0.0f;			  // 縁から外へ吹き出す速さ（px/秒）。マイナスは吸い込む
	float inherit = 1.0f;			  // 発生源の動きを、どれだけ流れに伝えるか（1 = 100%）
	float start = 0.0f, end = 0.0f;	  // 出す時間（秒）。end の0は「最後まで」
	float interval = 1.0f, length = 0.1f;
	float noise = 0.3f, noise_size = 60.0f;	 // ムラ（1 = 100%）と、その大きさ（px）
	// 前のフレームからの動き（link_motion が入れる）。飛び移ったときは0
	float dx = 0.0f, dy = 0.0f, dx2 = 0.0f, dy2 = 0.0f, dangle = 0.0f;

	bool operator==(const SourceParams&) const = default;
};

enum class ObstacleKind { None = 0, Layer, Circle, Box };  // solids.hlsli と同じ値

// 障害物。流れも煙も通さない
struct ObstacleParams {
	ObstacleKind kind = ObstacleKind::None;
	Channel channel = Channel::Alpha;  // Layer だけ。この値が50%より大きい所が障害物になる
	bool invert = false;			   // Layer だけ。絵のない所（絵の外の全部も）を障害物にする
	uint64_t picture = 0;			   // SourceParams と同じ
	int body = 0;
	float x = 0.0f, y = 0.0f;
	float width = 150.0f, height = 150.0f, angle = 0.0f;  // Circle の幅は直径。Layer では拡大率（1 = 等倍。マイナスは裏返し）
	float slip = 1.0f;									  // すべり（1 = 100%：縁に沿った流れを妨げない、0：縁の流れは障害物と一緒に動く）
	// 前のフレームからの動き（link_motion が入れる）。飛び移ったときは0
	float dx = 0.0f, dy = 0.0f, dwidth = 0.0f, dheight = 0.0f, dangle = 0.0f;

	bool operator==(const ObstacleParams&) const = default;
};

enum class ForceKind { None = 0, Pull, Push, Swirl, Wind };	 // 引き寄せ、押し出し、渦巻き、風の帯

// 力の場。見えないまま、まわりの空気を動かす
struct ForceParams {
	ForceKind kind = ForceKind::None;
	float x = 0.0f, y = 0.0f;
	float size = 300.0f;	  // 直径。Wind は帯の太さ
	float strength = 1.0f;	  // 強さ（1 = 100%）。マイナスは逆向き
	float direction = 0.0f;	  // Wind だけ。吹く向き
	float blur = 0.5f;		  // 縁から内側へ、どれだけを薄くなる幅にするか（1 = 100%）

	bool operator==(const ForceParams&) const = default;
};

// 絵の置き方。真ん中の位置、拡大率（1 = 等倍。マイナスは裏返し）、角度
struct Pose {
	float x = 0.0f, y = 0.0f, scale_x = 1.0f, scale_y = 1.0f, angle = 0.0f;

	bool operator==(const Pose&) const = default;
};
// 「流体化」を掛けた絵
struct SheetParams {
	uint64_t picture = 0;  // 絵の形の番号（sim/pictures.h）。0なら、画面全体に絵があるとみなす
	Pose pose;
	float melt = 0.0f, flow = 0.0f;	 // 溶ける強さと、流れる強さ（1 = 100%）
	// 前のフレームからのつながり（link_motion が入れる）
	Pose from;			// 前のフレームの pose
	bool leap = false;	// 前のフレームから飛び移ったか

	bool operator==(const SheetParams&) const = default;
};

// フレームごとに変わってよい値（移動や中間点を付けられる項目）
struct FrameParams {
	double speed = 1.0;		// 速さ（1 = 100%）。0なら止まる
	double buoyancy = 1.0;	// 上がる力（1 = 100%）
	double weight = 0.0;	// 重さ（1 = 100%）
	double up = -90.0;		// 上の向き
	double swirl = 0.2;		// 渦（1 = 画面の100）
	double cooling = 2.0;	// 冷める時間（秒）。0は「冷めない」
	double fade = 4.0;		// 消える時間（秒）。0は「消えない」
	double damping = 0.0;	// 止まる時間（秒）。0は「止まらない」
	double wind = 0.0, wind_direction = 0.0;	// 風（px/秒）と、風の向き
	double viscosity = 0.0, diffusion = 0.0;	// 粘りと広がり（1 = 画面の100）
	// 乱れ（1 = 画面の100）と、その模様の大きさ（px）・変化（1 = 100%）・細かさ・シード
	double turbulence = 0.15, turb_size = 200.0, turb_change = 1.0, turb_detail = 3.0, turb_seed = 0.0;
	bool turb_inside = true;  // 煙の中だけを乱す
	std::array<SourceParams, kMaxSources> sources = { SourceParams{ SourceKind::Point } };
	std::array<ObstacleParams, kMaxObstacles> obstacles;
	std::array<ForceParams, kMaxForces> forces;
	SheetParams sheet;	// 「流体化」だけ
	// 前のフレームからのつながり（link_motion が入れる）
	double clock = 0.0;		 // 流れの時計が、このフレームの終わりに、始まりからの時間よりどれだけ進んでいるか（秒）。「速さ」が100%なら0
	double turb_clock = 0.0;  // 乱流の模様の時計も同じ。「変化」も100%なら0
	double gust_x = 0.0, gust_y = 0.0;	// 前のフレームから、風がどれだけ変わったか（px/秒）

	bool operator==(const FrameParams&) const = default;
};

enum class Coloring { Source = 0, Amount, Heat, Speed };	// 塗り方：発生源の色、濃さ・温度・速さでグラデーション（smoke_cs.hlsl と同じ値）
constexpr int kMaxStops = 8;
enum class Style { Smoke = 0, Ink, Paint };	// 煙、インク、絵の具の描き方

// 見た目だけに効く値。変えても流れは計算し直さない
struct LookParams {
	struct Color {
		float r = 1.0f, g = 1.0f, b = 1.0f;
	};
	struct Stop {
		Color color;
		float at = 0.0f;  // 位置（0〜1）
	};
	std::array<Color, kMaxSources> colors;	// 発生源ごとの色。絵の色を使う発生源では使わない
	double density = 1.0;					// 濃さ（1 = 100%）
	Style style = Style::Smoke;
	// 色
	Coloring coloring = Coloring::Source;
	std::array<Stop, kMaxStops> gradient = { Stop{ { 0.0f, 0.0f, 0.0f }, 0.0f }, Stop{ { 0.5f, 0.5f, 0.5f }, 0.5f }, Stop{ {}, 1.0f } };
	int stops = 3;				  // gradient の、使う数。位置の順に並べておく
	double gradient_width = 1.0;  // 幅（1 = 100%）
	// 光と影（1 = 100%。softness は 1 = 画面の100）
	double contrast = 1.0, softness = 0.5, shadow = 0.5, relief = 0.3;
	Color shadow_color = { 32 / 255.0f, 40 / 255.0f, 56 / 255.0f };
	double light_direction = -60.0;	 // ライトのある向き（度）
	Color light_color;
	double light_strength = 1.0;
	// インク（1 = 100%）。光と影はインクと絵の具に、これは煙に効かない
	double absorb = 1.0, bleed = 0.2, pool = 0.2;  // 吸収、にじみ、縁のたまり
	// 仕上げ
	double exposure = 1.0;					// 露出（倍）
	double glow = 0.0, glow_size = 40.0;	// 光のにじみ（1 = 100%）と、その広さ（px）
};

} // namespace f2d

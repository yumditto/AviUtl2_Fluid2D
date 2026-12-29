// 流れの計算に効く値。これが同じなら、同じフレームは同じ結果になる（見た目だけの値は入れない）
// 位置と長さは画面の px（右と下がプラス、原点は画面の真ん中）
#pragma once

namespace f2d {

// 流れの始めから終わりまで変わらない値
struct SimSetup {
	int width = 1920, height = 1080;  // 画面
	int rate = 60, scale = 1;		  // フレームレート = rate / scale
	double cell = 2.0;				  // 流速の升目1つの大きさ（px）。計算解像度 1/2 なら 2
	double texel = 1.0;				  // 煙の画像の1画素の大きさ（px）。色の解像度 等倍 なら 1
	int substeps = 0;				  // 1フレームを何回に分けるか。0は自動
	double preroll = 1.0;			  // 始まる前に計算しておく秒数

	bool operator==(const SimSetup&) const = default;
};

struct SourceParams {
	double x = 0.0, y = 300.0;
	double size = 40.0;	 // 直径
	double blur = 20.0;
	double heat = 1.0;	 // 1 = 100%
	double smoke = 1.0;	 // 1 = 100%

	bool operator==(const SourceParams&) const = default;
};

// フレームごとに変わってよい値（移動や中間点を付けられる項目）
struct FrameParams {
	double buoyancy = 1.0;	// 上がる力（1 = 100%）
	double cooling = 2.0;	// 冷める時間（秒）。0は「冷めない」
	double fade = 4.0;		// 消える時間（秒）。0は「消えない」
	SourceParams source;

	bool operator==(const FrameParams&) const = default;
};

// 見た目だけに効く値。変えても流れは計算し直さない
struct LookParams {
	float color[3] = { 1.0f, 1.0f, 1.0f };	// 発生源1の色
	double density = 1.0;					// 濃さ（1 = 100%）
};

} // namespace f2d

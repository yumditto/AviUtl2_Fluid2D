// 流れの計算に効く値。これが同じなら、同じフレームは同じ結果になる（見た目だけの値は入れない）
// 位置と長さは画面の px（右と下がプラス、原点は画面の真ん中）
#pragma once

namespace f2d {

struct SourceParams {
	double x = 0.0, y = 300.0;
	double size = 40.0;	 // 直径
	double blur = 20.0;
	double heat = 1.0;	// 1 = 100%

	bool operator==(const SourceParams&) const = default;
};

struct SimParams {
	int width = 1920, height = 1080;  // 画面
	int rate = 60, scale = 1;		  // フレームレート = rate / scale
	double cell = 2.0;				  // 流速の升目1つの大きさ（px）。計算解像度 1/2 なら 2
	int substeps = 0;				  // 1フレームを何回に分けるか。0は自動
	double preroll = 1.0;			  // 始まる前に計算しておく秒数
	double buoyancy = 1.0;			  // 上がる力（1 = 100%）
	double cooling = 2.0;			  // 冷める時間（秒）。0は「冷めない」
	SourceParams source;

	bool operator==(const SimParams&) const = default;
};

} // namespace f2d

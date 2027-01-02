// 状態から絵を作る。流れは計算し直さない
#pragma once
#include <memory>
#include <string>

#include "core/params.h"
#include "sim/canvas.h"
#include "sim/device.h"
#include "sim/solver.h"

namespace f2d::sim {

enum class View { Velocity = 0, Pressure = 1, Heat = 2, Source = 3, Obstacle = 4, Result = 5, FlowMap = 6 };  // 4まで：view_cs.hlsl の kind

// 「流体化」した絵の見せ方
struct SheetLook {
	ID3D11ShaderResourceView* picture = nullptr;  // 今のフレームの絵（乗算済みアルファ）
	UINT width = 0, height = 0;					  // その画素の数
	Pose pose;			   // 画面での置き方（真ん中からの位置、絵の1画素の大きさ、角度）
	double restore = 0.0;  // 復元度（1 = 100%）
	double left = 1.0;	   // 薄くなる時間で、残った割合
	bool goes_on = false;  // 絵の外を、縁の色の続きにするか（画面全体の絵）。でなければ透明
	double bleed = 0.0;	   // にじみ（1 = 100%）
	double edge = 0.0;	   // 流れ出る端から、だんだん透明にする幅（px）。絵に掛からない長さにする
};

class Look {
public:
	// target（画面と同じ大きさ）に、煙の絵か確認表示を描く。StateScope の中で呼ぶ
	bool draw(Device& device, Solver& solver, const FluidState& state, View view, const LookParams& params, ID3D11Texture2D* target, std::wstring& error);
	// 「流体化」した絵を描く。flow_map なら、絵の代わりに流れマップを見せる（「絵を出し続ける」では、流れマップがないので、絵のまま）
	bool draw_sheet(Device& device, Solver& solver, const FluidState& state, const SheetLook& look, bool flow_map, ID3D11Texture2D* target, std::wstring& error);

private:
	// target に直接書けなければ own_ に書く。finish で target に写す
	bool open_target(Device& device, ID3D11Texture2D* target, Dispatch& pass, std::wstring& error);
	void finish(Device& device, ID3D11Texture2D* target);
	// 煙・インク・絵の具の絵を pass.output に描く。pass には、書く所と大きさが入っている
	bool draw_smoke(Device& device, Solver& solver, const FluidState& state, const LookParams& params, UINT width, UINT height, Dispatch& pass, std::wstring& error);
	// 煙の量（と、絵の色）を半分ずつ縮めた絵を、canvas_ に作る
	bool shrink_smoke(Device& device, const FluidState& state, bool tint, std::wstring& error);
	// 下書きの canvas_->drawn を用意する
	bool open_drawn(Device& device, UINT width, UINT height, std::wstring& error);
	// canvas_->drawn に、光のにじみを重ねて、pass.output に書く
	bool add_glow(Device& device, Solver& solver, const LookParams& params, Dispatch& pass, std::wstring& error);

	struct Shaders {
		ComPtr<ID3D11ComputeShader> view, smoke, ink, paint;
	};
	Shaders shaders_[2];  // 障害物がないときと、あるとき
	ComPtr<ID3D11ComputeShader> light_, glow_bright_, glow_, glow_last_;
	ComPtr<ID3D11ComputeShader> home_shader_, sheet_, dye_, dye_solid_, bleed_;
	Shrinker shrinker_;
	std::shared_ptr<Canvas> canvas_;
	Device::Texture own_;  // target に直接書けないときだけ使う
	Chain small_;		   // 絵と、それを半分ずつ縮めた絵（「流体化」だけ）
	ComPtr<ID3D11UnorderedAccessView> output_;
	int generation_ = 0;
};

} // namespace f2d::sim

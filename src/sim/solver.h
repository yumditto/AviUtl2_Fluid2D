// 流れを1フレーム進める（docs/01_構成案.md の2章）
#pragma once
#include <memory>
#include <optional>
#include <utility>

#include "core/grid.h"
#include "core/params.h"
#include "core/stepping.h"
#include "sim/device.h"
#include "sim/multigrid.h"

namespace f2d::sim {

// 1フレームの状態。控えに残すときと同じ形式で持つ（計算中だけ細かい数にすると、控えから始めたとき絵が変わるため）
struct FluidState {
	Device::Texture velocity;  // 32bit×2、(nx+1)×(ny+1)。升目の左の辺の横向きと、上の辺の縦向き（px/秒）
	Device::Texture heat;	   // 16bit×2、nx×ny。熱と燃料
	Device::Texture smoke;	   // 16bit×4、smoke_x×smoke_y。発生源1〜4の煙の量

	explicit operator bool() const { return smoke.texture != nullptr; }
	bool create(Device& device, const Grid& grid, std::wstring& error, Device::Place place = Device::Place::Vram);
	void clear(Device& device) const;  // 何もない、止まった状態
	void copy_from(Device& device, const FluidState& other) const;
	static size_t bytes(const Grid& grid);	// 1フレーム分の大きさ
};

// 計算の途中の入れ物。中身は1フレームの計算が終わったら要らないので、同じ升目の流体どうしで分け合う
class Solver {
public:
	// このデバイスと升目の物。まだなければ作る。作れなければ nullptr
	static std::shared_ptr<Solver> share(Device& device, const Grid& grid, std::wstring& error);
	// これからの計算に使う値を決める
	bool use(Device& device, const SimSetup& setup, const FrameParams& params, std::wstring& error);
	// from の次のフレームの状態を to に作る（from は変えない。from と to は別の物）
	void step_frame(Device& device, const FluidState& from, const FluidState& to);
	// 今の状態から次に使う圧力（確認表示用。状態は変えない）
	const Device::Texture& next_pressure(Device& device, const FluidState& state);
	// テスト用：次に圧力を解く前の流速と、最後の1回で圧力を引いたあとの流速
	const Device::Texture& forced(Device& device, const FluidState& state);
	const Device::Texture& flow() const { return velocity_[1]; }

	const Grid& grid() const { return grid_; }
	ID3D11Buffer* constants() const { return step_constants_.Get(); }

private:
	bool prepare(Device& device, const Grid& grid, std::wstring& error);
	void add_forces(Device& device, const FluidState& state);
	void solve_pressure(Device& device);

	ID3D11Device* device_ = nullptr;  // どのデバイスの物か
	Grid grid_;
	Stepping stepping_;
	std::optional<std::pair<SimSetup, FrameParams>> used_;	// 今の定数を作った値
	Multigrid multigrid_;
	Device::Texture velocity_[2], heat_[2], smoke_;	 // 計算の途中
	ComPtr<ID3D11Buffer> step_constants_, last_constants_;	// 最後の1回だけ、1フレーム分を冷まして消す
	ComPtr<ID3D11ComputeShader> emit_, force_, divergence_, project_, advect_velocity_, correct_velocity_, advect_heat_, correct_heat_, advect_smoke_;
};

} // namespace f2d::sim

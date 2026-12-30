// 流れを1フレーム進める（docs/01_構成案.md の2章）
#pragma once
#include <memory>
#include <optional>
#include <vector>

#include "core/emission.h"
#include "core/grid.h"
#include "core/params.h"
#include "core/stepping.h"
#include "sim/device.h"
#include "sim/multigrid.h"
#include "sim/pictures.h"

namespace f2d::sim {

// 1フレームの状態。控えに残すときと同じ形式で持つ（計算中だけ細かい数にすると、控えから始めたとき絵が変わるため）
struct FluidState {
	Device::Texture velocity;  // 32bit×2、(nx+1)×(ny+1)。升目の左の辺の横向きと、上の辺の縦向き（px/秒）
	Device::Texture heat;	   // 16bit×2、nx×ny。熱と燃料
	Device::Texture smoke;	   // 16bit×4、smoke_x×smoke_y。発生源1〜4の煙の量
	Device::Texture tint;	   // 16bit×4、煙と同じ大きさ。絵の色を使う発生源の、色×量の合計（grid.tint のときだけ）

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
	// これからの計算に使う値を決める。frame は計算するフレームの番号（始まりが0）
	// pictures にない絵からは、何も出さない
	bool use(Device& device, const SimSetup& setup, const FrameParams& params, int frame, Pictures* pictures, std::wstring& error);
	// from の次のフレームの状態を to に作る（from は変えない。from と to は別の物）
	void step_frame(Device& device, const FluidState& from, const FluidState& to);
	// 今の状態から次に使う圧力（確認表示用。状態は変えない）
	const Device::Texture& next_pressure(Device& device, const FluidState& state);
	// テスト用：次に圧力を解く前の流速と、最後の1回で圧力を引いたあとの流速
	const Device::Texture& forced(Device& device, const FluidState& state);
	const Device::Texture& flow() const { return velocity_[1]; }

	const Grid& grid() const { return grid_; }
	ID3D11Buffer* constants() const { return step_constants_.Get(); }
	ID3D11Buffer* sources() const { return sources_.back().Get(); }  // フレームの終わりの発生源
	std::array<ID3D11ShaderResourceView*, kMaxSources> pictures() const;	 // 発生源の絵
	// k 番目の発生源は、絵の色を使うか
	bool has_color(size_t k) const { return used_ && used_->params.sources[k].kind == SourceKind::Layer && used_->params.sources[k].channel == Channel::Color; }

private:
	bool prepare(Device& device, const Grid& grid, std::wstring& error);
	void add_forces(Device& device, const FluidState& state, ID3D11Buffer* sources);
	void solve_pressure(Device& device, ID3D11Buffer* sources);

	ID3D11Device* device_ = nullptr;  // どのデバイスの物か
	Grid grid_;
	Stepping stepping_;
	struct Used {
		SimSetup setup;
		FrameParams params;
		int frame;
		std::array<uint64_t, kMaxSources> pictures;	 // 使えた絵
		bool operator==(const Used&) const = default;
	};
	std::optional<Used> used_;	// 今の定数を作った値
	Multigrid multigrid_;
	Device::Texture velocity_[2], heat_[2], smoke_, tint_;	// 計算の途中
	std::array<Stamp, kMaxSources> stamps_;
	ComPtr<ID3D11Buffer> step_constants_, last_constants_;	// 最後の1回だけ、1フレーム分を冷まして消す
	std::vector<ComPtr<ID3D11Buffer>> sources_;			   // 1フレームの中の、回ごとの発生源
	ComPtr<ID3D11ComputeShader> emit_, force_, divergence_, project_, advect_velocity_, correct_velocity_, advect_heat_, correct_heat_, advect_smoke_;
};

} // namespace f2d::sim

// 流れを1フレーム進める（docs/01_構成案.md の2章）
#pragma once
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "core/emission.h"
#include "core/grid.h"
#include "core/motion.h"
#include "core/obstacles.h"
#include "core/params.h"
#include "core/stepping.h"
#include "sim/device.h"
#include "sim/multigrid.h"
#include "sim/pictures.h"
#include "sim/shape.h"

namespace f2d::sim {

// 1フレームの状態。控えに残すときと同じ形式で持つ（計算中だけ細かい数にすると、控えから始めたとき絵が変わるため）
struct FluidState {
	Device::Texture velocity;  // 32bit×2、(nx+1)×(ny+1)。升目の左の辺の横向きと、上の辺の縦向き（px/秒）
	Device::Texture heat;	   // 16bit×2、nx×ny。熱と燃料
	Device::Texture smoke;	   // 16bit×4、smoke_x×smoke_y。発生源1〜4の煙の量
	Device::Texture tint;	   // 16bit×4、煙と同じ大きさ。絵の色を使う発生源の、色×量の合計（grid.tint のときだけ）
	Device::Texture warp;	   // 「流体化」（grid.map）で、熱・煙・色の代わりに持つ、絵の曲がり方（sheet.hlsli）。32bit×4、smoke_x×smoke_y

	explicit operator bool() const { return velocity.texture != nullptr; }
	bool create(Device& device, const Grid& grid, std::wstring& error, Device::Place place = Device::Place::Vram);
	void clear(Device& device, const std::array<float, 2>& wind = {}) const;  // 煙も熱もなく（「流体化」では、絵が曲がっていなくて）、風だけが吹いている状態
	void copy_from(Device& device, const FluidState& other) const;
	static size_t bytes(const Grid& grid);	// 1フレーム分の大きさ
};

// 計算の途中の入れ物。中身は1フレームの計算が終わったら要らないので、同じ升目の流体どうしで分け合う
class Solver {
public:
	// このデバイスと升目の物。まだなければ作る。作れなければ nullptr
	static std::shared_ptr<Solver> share(Device& device, const Grid& grid, std::wstring& error);
	// これからの計算に使う値を決める。frame は計算するフレームの番号（始まりが0）
	// pictures にない絵からは、何も出さない。障害物にもしない
	bool use(Device& device, const SimSetup& setup, const FrameParams& params, int frame, Pictures* pictures, std::wstring& error);
	// from の次のフレームの状態を to に作る（from は変えない。from と to は別の物）
	void step_frame(Device& device, const FluidState& from, const FluidState& to);
	// 今の状態から次に使う圧力（確認表示用。状態は変えない）
	const Device::Texture& next_pressure(Device& device, const FluidState& state);
	// テスト用：次に圧力を解く前の流速と、最後の1回で圧力を引いたあとの流速
	const Device::Texture& forced(Device& device, const FluidState& state);
	const Device::Texture& flow() const { return grid_.solid ? spread_ : velocity_[1]; }
	// テスト用：升目の辺の、障害物でふさがれずに開いている割合（grid().solid のときだけ）
	const Device::Texture& open() const { return multigrid_.open(); }
	const Solids& solids() const { return steps_.back().solids; }  // フレームの終わりの障害物

	const Grid& grid() const { return grid_; }
	// 絵や確認表示を描くときに要る、フレームの終わりの発生源と障害物を入れる
	void add_things(Dispatch& pass) const { add_things(pass, steps_.back()); }
	// use で決めた値（発生源と障害物の位置など）から作る、短い値。同じ値なら同じになる
	uint64_t values() const { return values_; }
	// 絵を描く間だけ使う入れ物（「流体化」で、画素の角ごとの、元の位置）。同じ升目の流体どうしで分け合う。作れなければ nullptr
	const Device::Texture* corners(Device& device, UINT width, UINT height, std::wstring& error);
	// k 番目の発生源は、絵の色を使うか
	bool has_color(size_t k) const { return used_ && used_->params.sources[k].kind == SourceKind::Layer && used_->params.sources[k].channel == Channel::Color; }

private:
	// 1フレームの中の、1回分の発生源と障害物
	struct Step {
		ComPtr<ID3D11Buffer> source_constants, solid_constants, motion_constants, sheet_constants;
		Solids solids;
	};
	bool prepare(Device& device, const Grid& grid, std::wstring& error);
	void add_things(Dispatch& pass, const Step& step) const;
	void open_faces(Device& device, const Step& step);
	// velocity・heat・smoke から、力を足した流れ（velocity_[0]）と、発生源の熱を足した熱（heat_[0]）を作る
	void add_forces(Device& device, const Device::Texture& velocity, const Device::Texture& heat, const Device::Texture& smoke, const Step& step);
	// from を縦と横に広げて to に書く。middle は途中の入れ物
	void blur(Device& device, const ComPtr<ID3D11ComputeShader>& shader, const std::array<ComPtr<ID3D11Buffer>, 2>& constants, const Step& step, const Device::Texture& from, const Device::Texture& middle, const Device::Texture& to) const;
	void solve_pressure(Device& device, const Step& step);
	// state から、力を足した流れを作る
	void add_forces(Device& device, const FluidState& state);
	void step_map(Device& device, const FluidState& from, const FluidState& to);
	void make_cover(Device& device, const Step& step, const Device::Texture& warp);
	// 1回分の、力、圧力、流速の移動。left は残りの回数。heat_moves は、熱も流すか
	void move_flow(Device& device, const Step& step, int left, const Device::Texture& velocity, const Device::Texture& heat, const Device::Texture& smoke, const Device::Texture& out);
	// shader に、流速と、なめらかにした流速を渡して、何かを流す
	void carry(Device& device, const ComPtr<ID3D11ComputeShader>& shader, const Step& step, std::array<ID3D11ShaderResourceView*, 2> inputs, const Device::Texture& out, const Device::Texture* out2 = nullptr) const;
	// out の全部の画素を計算する
	void dispatch(Device& device, const ComPtr<ID3D11ComputeShader>& shader, const Step& step, std::array<ID3D11ShaderResourceView*, 3> inputs, const Device::Texture& out,
				  const Device::Texture* out2 = nullptr, const Device::Texture* eddies = nullptr) const;

	ID3D11Device* device_ = nullptr;  // どのデバイスの物か
	Grid grid_;
	Stepping stepping_;
	bool still_ = false;	 // 「速さ」が0で、前のフレームのまま止まっているか
	bool sheet_moves_ = false;	// 「流体化」した絵が、前のフレームから動いたか
	bool stirred_ = false;	 // 渦か乱れがあるか
	struct Used {
		SimSetup setup;
		FrameParams params;
		int frame;
		std::array<uint64_t, kMaxSources> pictures;	 // 使えた絵
		std::array<uint64_t, kMaxObstacles> shapes;
		uint64_t sheet;
		bool operator==(const Used&) const = default;
	};
	std::optional<Used> used_;	// 今の定数を作った値
	uint64_t values_ = 0;
	Multigrid multigrid_;
	Device::Texture velocity_[2], heat_[2], smoke_, tint_;	// 計算の途中
	Device::Texture warp_, cover_;	// 「流体化」の、計算の途中の曲がり方と、升目ごとの絵の濃さ
	Device::Texture corners_;
	Device::Texture spread_;  // 障害物の中まで広げた流れ（障害物があるときだけ）
	Device::Texture turned_[2];	 // 「高品質」で、圧力が変えた分を2倍にして引いた流速と、それを障害物の中まで広げた物
	Device::Texture eddies_;  // 力を足すときは、升目の角ごとの、回る速さと乱流の模様。流すときは、なめらかにした流速
	std::array<Stamp, kMaxSources> stamps_;
	std::array<Shape, kMaxObstacles> shapes_;
	struct Opened {
		Solids solids;
		std::array<uint64_t, kMaxObstacles> shapes;
		bool operator==(const Opened&) const = default;
	};
	std::optional<Opened> opened_;	// multigrid_ の open を作った障害物
	ComPtr<ID3D11Buffer> step_constants_;
	std::array<ComPtr<ID3D11Buffer>, 2> thicken_, spread_smoke_, spread_heat_;	// 粘りと、煙・熱の広がり（横と縦）。なければ空
	std::vector<Step> steps_;
	ComPtr<ID3D11ComputeShader> open_, flow_, emit_, force_, divergence_, project_, project_turned_, advect_velocity_, correct_velocity_, advect_heat_, correct_heat_, advect_smoke_, advect_warp_, cover_shader_, eddy_, gentle_, gentle_across_, blur_, blur_flow_;
};

} // namespace f2d::sim

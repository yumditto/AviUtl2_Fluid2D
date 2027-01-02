// 「流体」と「流体化」で同じ所：計算の途中を持ち、頼まれたフレームまで計算して、絵を出す
#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "cloth.h"
#include "history.h"
#include "items.h"
#include "layers.h"
#include "precompute.h"
#include "sdk.h"
#include "sim/look.h"
#include "sim/pool.h"

namespace f2d {

// 計算の時間を集めて、ときどきログに出す
class TimeLog {
public:
	void add(double ms, const SimSetup& setup, const Grid& grid);
	// 今の画面の大きさで計算した、全部のフレームの時間。重さが違うので、計算の質と、障害物があるかで分ける。まだなければ空
	std::wstring total() const;

private:
	struct Total {
		double sum = 0.0, most = 0.0;
		int count = 0;
	};
	static constexpr int kFirst = 120, kLater = 1200;  // 最初は早めに、あとはたまに
	int width_ = 0, height_ = 0;
	Grid grid_;
	double sum_ = 0.0, most_ = 0.0;
	int count_ = 0, next_ = kFirst;
	std::array<Total, 4> totals_;
};

// 1つのエフェクトの計算の途中。「流体化」をグループ制御などに付けると、1つのエフェクトが何個もの物に掛かるので、物ごとに作る
struct Instance {
	explicit Instance(const ui::EffectItems& which);

	const ui::EffectItems& items;
	Layers layers;
	Cloth cloth;  // 「流体化」だけ
	History history;
	sim::Fluid preview;
	std::unique_ptr<sim::Fluid> saving;	 // 書き出しの品質が違うときだけ使う。プレビューの状態を残しておくため
	sim::Look look;
	sim::Device::Texture copy;	// 「流体化」：掛けた絵の写し
	int copied = 0;				// それを作ったときの、デバイスの世代
	TimeLog times;
	bool failed = false, lacked = false;  // 同じことを毎フレームログに出さない
	bool drawing = false;
	int reported = 0;  // ログに出した、計算し直して違った所の数
	std::vector<std::wstring> origins;	// そのうち、始めの何個かの短い説明

	// 計算する。gpu().mutex を持たないで呼ぶ。終わると、show で絵を出せる
	struct Work {
		sim::Fluid* fluid = nullptr;
		std::shared_ptr<const Record> record;
		precompute::Status job;
		int now = 0, count = 1;	 // 今のフレームと、オブジェクトの長さ
		bool lacks = false;		 // 別のレイヤーの、過去の絵が足りないか
	};
	// device は、本体の絵のデバイス。little なら、少しだけ（1フレームは必ず）計算して終わる
	bool calculate(FILTER_PROC_VIDEO& video, bool saving, ID3D11Device* device, bool little, Work& out, std::wstring& error);
	// 本体の絵に、draw で描き、計算の途中なら帯を重ねる
	using Draw = std::function<bool(sim::Simulation&, ID3D11Texture2D* target, std::wstring& error)>;
	bool show(const Work& work, ID3D11Texture2D* target, const Draw& draw, std::wstring& error);
	// 残している計算の途中を捨てて、ログに出す。gpu().mutex を持って呼ぶ
	void clear();

private:
	bool compute(FILTER_PROC_VIDEO& video, sim::Fluid& fluid, sim::Pool::Request& request, bool saving, bool& lacks, std::wstring& error);
	void report_differences();
};

// 2つの描画が、お互いを使っているとき、くり返しに入らないための印
struct DrawingMark {
	bool& on;
	explicit DrawingMark(bool& flag) : on(flag) { on = true; }
	~DrawingMark() { on = false; }
	DrawingMark(const DrawingMark&) = delete;
	DrawingMark& operator=(const DrawingMark&) = delete;
};

// 1つのエフェクトの Instance の集まり。本体の userdata にする
class Effect {
public:
	Effect(int64_t id, const ui::EffectItems& items);
	~Effect();
	Effect(const Effect&) = delete;
	Effect& operator=(const Effect&) = delete;

	// この描画の物。なければ作る
	Instance& of(const OBJECT_INFO& object);
	bool clear();  // まだ描いていなければ false。gpu().mutex を持って呼ぶ

private:
	struct One {
		std::unique_ptr<Instance> instance;
		long long drawn = 0;
	};
	int64_t id_;
	const ui::EffectItems& items_;
	std::map<int64_t, One> all_;  // 描く物のID → 計算の途中
	long long draws_ = 0;
};

} // namespace f2d

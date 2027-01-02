// 「流体」と「流体化」で同じ所：計算の途中を持ち、頼まれたフレームまで計算して、絵を出す
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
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
	// quiet なら、集めるだけで、ログに出さない
	void add(double ms, const SimSetup& setup, const Grid& grid, bool quiet = false);
	// 今の画面の大きさで計算した、全部のフレームの時間。重さが違うので、計算の質と、障害物があるかで分ける
	struct Total {
		double sum = 0.0, most = 0.0;
		int count = 0;
		void add(double ms) { *this += Total{ ms, ms, 1 }; }
		Total& operator+=(const Total& o) {
			sum += o.sum;
			most = std::max(most, o.most);
			count += o.count;
			return *this;
		}
	};
	using Totals = std::array<Total, 4>;
	const Totals& totals() const { return totals_; }

private:
	static constexpr int kFirst = 120, kLater = 1200;  // 最初は早めに、あとはたまに
	int width_ = 0, height_ = 0;
	Grid grid_;
	double sum_ = 0.0, most_ = 0.0;
	int count_ = 0, next_ = kFirst;
	Totals totals_;
};

// 1つのエフェクトの計算の途中。「流体化」は、グループ制御に付けたときや個別オブジェクトでは、1つのエフェクトが何個もの物に掛かるので、物ごとに作る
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
	sim::GpuClock draw_clock;
	int draw_generation = 0;	// それを作ったときの、デバイスの世代
	TimeLog::Total draw_times;	// 計算した結果から絵を描く時間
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
	// 残している計算の途中を捨てる。gpu().mutex を持って呼ぶ
	struct Cleared {
		size_t vram = 0, memory = 0;			   // 捨てたフレームの数
		double vram_bytes = 0.0, memory_bytes = 0.0;  // その大きさ
		long long computed = 0, compared = 0, different = 0;
		int first = 0;		// 最初に違ったフレーム
		double most = 0.0;	// いちばん大きい違い
		std::vector<std::wstring> origins;
		TimeLog::Totals times;
		TimeLog::Total draw_times;
		size_t pictures = 0;  // 残した、過去の絵
		double picture_bytes = 0.0;
	};
	void clear(Cleared& sum);
	// 同じエフェクトの、いくつ目の物かと、全部でいくつか（Effect が入れる）。「VRAMの上限」などを等しく分け、くり返しのログは最初の物だけが出す
	int index = 0, together = 1;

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

	// この描画の物。なければ作る。文字ごとなどに分かれた物では、1つずつ別にする
	Instance& of(const OBJECT_INFO& object);
	bool clear();  // 全部の計算の途中を捨てて、ログに出す。まだ描いていなければ false。gpu().mutex を持って呼ぶ

private:
	struct One {
		std::unique_ptr<Instance> instance;
		long long drawn = 0;
	};
	int64_t id_;
	const ui::EffectItems& items_;
	std::map<std::pair<int64_t, int>, One> all_;  // 描く物のIDと、個別オブジェクトの番号 → 計算の途中
	long long draws_ = 0;
};

} // namespace f2d

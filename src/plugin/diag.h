// S0の診断：SDKに書かれていない動き（docs/05_未確認事項.md）を実機のログで確かめる。F2D_DIAG が1のときだけ入る
// ログは「[診断 #番号] …」。番号は docs/05 の番号
#pragma once
#include <array>
#include <atomic>
#include <chrono>
#include <map>
#include <string>
#include <vector>

#include "sdk.h"
#include "sim/painter.h"

namespace f2d::diag {

enum class Effect { Fluid, Fluidize };

// 描いたときの値を覚えておき、あとのフレームで「過去の値」を読んだ結果と比べる
class PastCheck {
public:
	static constexpr int kValues = 8;
	using Values = std::array<double, kValues>;
	static constexpr int kBack = 10;	 // 何フレーム前を読むか
	static constexpr int kEnough = 20;	 // これだけ比べたらログに出す

	void remember(int frame, const Values& v);
	// frame の値として読めた v を比べる。kEnough 回たまったら true（ログを出すとき）
	bool compare(int frame, const Values& now, const Values& v);
	bool has(int frame) const { return seen_.count(frame) != 0; }
	void clear();
	int compared = 0, matched = 0;
	double worst = 0.0;

private:
	std::map<int, Values> seen_;
};

// 「流体」1つ分
int next_serial();
struct FluidState {
	const int serial = next_serial();  // 入れ物（func_create ごと）の番号
	sim::Counter counter;
	int draws = 0;
	bool counter_failed = false;
	unsigned long long alias_hash = 0, values_hash = 0;
	int alias_frame = -1;
	int alias_logs = 0;
	double alias_ms_sum = 0.0, alias_ms_max = 0.0;
	int alias_count = 0;
	PastCheck track, self_pose;
	int group_logs = 0;
	std::vector<std::string> done;	// 一度だけ出すログ
};

// 「流体化」1つ分
struct FluidizeState {
	int draws = 0;
	double last_center = -1.0;
	int place_logs = 0;
	std::string last_place;
};

// func_proc_video の間だけ置く。同時に呼ばれた数、フレームの順番、参照フレーム、画面の大きさを記録する（#3・#12・#13）
class CallScope {
public:
	CallScope(FILTER_PROC_VIDEO* video, Effect effect);
	~CallScope();
	CallScope(const CallScope&) = delete;
	CallScope& operator=(const CallScope&) = delete;
};

void on_create(Effect effect, int64_t id);	// #16
void on_destroy(Effect effect, int64_t id);
void fluid_frame(FILTER_PROC_VIDEO* video, FluidState& state);
void fluidize_frame(FILTER_PROC_VIDEO* video, FluidizeState& state);

void register_events(HOST_APP_TABLE* app);
void shutdown();

//----------------------------------------------------------------------
// 診断のファイルどうしで使う物

// get_effect_track_value のフレーム番号の基準
enum class FrameBase { Unknown, Object, Scene };
FrameBase frame_base();
void set_frame_base(FrameBase base);

std::wstring to_wide(const char* utf8);
inline std::wstring to_wide(const std::string& s) { return to_wide(s.c_str()); }

using Clock = std::chrono::steady_clock;
inline double ms_since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

extern std::atomic<int> g_fluid_draws;	// 「流体」が描かれた回数
extern std::atomic<bool> g_show_done;	// true の間に描かれた「流体」は緑になる（「まとめて調べる」が終わった印）
void override_color(float color[4]);

// 起動してからの呼ばれ方をログに出す（#3・#16）
void log_calls();

// 「まとめて調べる」：描画のたびに呼ぶ
void auto_frame(FILTER_PROC_VIDEO* video, int serial);
void start_auto();	// ログの行を覚え始める

} // namespace f2d::diag

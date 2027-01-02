#include "items.h"

#include <algorithm>
#include <deque>
#include <initializer_list>
#include <string>
#include <utility>

#include "buttons.h"

namespace f2d::ui {

namespace {

using Op = FILTER_ITEM_HIDE_RULE::OPERATOR;
using Item = FILTER_ITEM_SELECT::ITEM;

constexpr double kPos = 10000.0;	// 座標の範囲（px）
constexpr double kAngle = 36000.0;	// 角度の範囲（100回転）
constexpr double kSeedMax = 99999.0;

// 選択肢（FILTER_ITEM_SELECT は非constのポインタを取るので静的な配列にする）
Item g_preset_list[] = { { L"煙", kPresetSmoke },	   { L"線香の煙", kPresetIncense }, { L"炎", kPresetFire }, { L"爆発", kPresetBlast }, { L"水中のインク", kPresetInk }, { L"絵の具", kPresetPaint },
						 { L"オーロラ", kPresetAurora }, { L"霧", kPresetFog },			{ L"魔法", kPresetMagic }, { L"ロゴの出現", kPresetLogo }, { nullptr, 0 } };
Item g_kind_list[] = { { L"煙", kSmoke }, { L"炎", kFire }, { L"インク", kInk }, { L"絵の具", kPaint }, { nullptr, 0 } };
Item g_source_count_list[] = { { L"1", 1 }, { L"2", 2 }, { L"3", 3 }, { L"4", 4 }, { nullptr, 0 } };
Item g_view_list[] = { { L"結果", kViewResult },	   { L"流速", kViewVelocity }, { L"圧力", kViewPressure },			{ L"温度", kViewHeat },
					   { L"障害物", kViewObstacle }, { L"発生源", kViewSource }, { L"キャッシュの状態", kViewCache }, { nullptr, 0 } };
Item g_source_kind_list[] = { { L"点", kSourcePoint },  { L"線", kSourceLine },		  { L"円", kSourceCircle }, { L"四角", kSourceBox },
							  { L"画面の辺", kSourceEdge }, { L"レイヤー", kSourceLayer }, { nullptr, 0 } };
Item g_edge_list[] = { { L"下", kEdgeBottom }, { L"上", kEdgeTop }, { L"左", kEdgeLeft }, { L"右", kEdgeRight }, { nullptr, 0 } };
Item g_source_channel_list[] = { { L"アルファ", kChannelAlpha }, { L"輝度", kChannelLuma }, { L"色", kChannelColor }, { nullptr, 0 } };
Item g_obstacle_channel_list[] = { { L"アルファ", kChannelAlpha }, { L"輝度", kChannelLuma }, { nullptr, 0 } };
Item g_timing_list[] = { { L"出し続ける", kTimingAlways }, { L"最初だけ", kTimingOnce }, { L"一定間隔", kTimingInterval }, { nullptr, 0 } };
Item g_count_list[] = { { L"0", 0 }, { L"1", 1 }, { L"2", 2 }, { L"3", 3 }, { L"4", 4 }, { nullptr, 0 } };
Item g_force_list[] = {
	{ L"引き寄せ", kForcePull }, { L"押し出し", kForcePush }, { L"渦巻き", kForceSwirl }, { L"風の帯", kForceWind }, { nullptr, 0 } };
Item g_obstacle_list[] = { { L"レイヤー", kObstacleLayer }, { L"円", kObstacleCircle }, { L"四角", kObstacleBox }, { nullptr, 0 } };
Item g_border_list[] = { { L"流れ出る", kBorderOpen }, { L"壁", kBorderWall }, { L"反対側へつながる", kBorderLoop }, { nullptr, 0 } };
Item g_paint_list[] = { { L"発生源の色", kPaintSource }, { L"濃さ", kPaintDensity },		   { L"温度", kPaintHeat },
						{ L"速さ", kPaintSpeed },		 { L"黒体放射", kPaintBlackBody }, { nullptr, 0 } };
Item g_output_list[] = { { L"絵", kOutputImage }, { L"流速", kOutputVelocity }, { nullptr, 0 } };
Item g_react_list[] = { { L"なし", kReactNone }, { L"音声ファイル", kReactSound }, { L"テンポ", kReactTempo }, { nullptr, 0 } };
Item g_band_list[] = { { L"全体", kBandAll }, { L"低い", kBandLow }, { L"中くらい", kBandMiddle }, { L"高い", kBandHigh }, { nullptr, 0 } };
Item g_beat_list[] = { { L"1拍", kBeat1 }, { L"2拍", kBeat2 }, { L"1小節", kBeatBar }, { nullptr, 0 } };
Item g_sim_size_list[] = { { L"1/4", kSimQuarter }, { L"1/2", kSimHalf }, { L"等倍", kSimFull }, { L"2倍", kSimDouble }, { nullptr, 0 } };
Item g_color_size_list[] = { { L"1/2", kColorHalf }, { L"等倍", kColorFull }, { L"2倍", kColorDouble }, { nullptr, 0 } };
Item g_substeps_list[] = { { L"自動", 0 }, { L"1", 1 }, { L"2", 2 }, { L"3", 3 }, { L"4", 4 }, { L"6", 6 }, { L"8", 8 }, { nullptr, 0 } };
Item g_quality_list[] = { { L"標準", kQualityStandard }, { L"高品質", kQualityHigh }, { nullptr, 0 } };
Item g_save_size_list[] = { { L"プレビューと同じ", kSaveSame }, { L"等倍", kSaveFull }, { L"2倍", kSaveDouble }, { nullptr, 0 } };
Item g_fluidize_kind_list[] = { { L"溶ける", kMelt }, { L"流れる", kFlow }, { L"燃える", kBurn }, { nullptr, 0 } };
Item g_range_list[] = { { L"画面全体", kRangeScreen }, { L"絵のまわり", kRangeImage }, { nullptr, 0 } };
Item g_fluidize_view_list[] = { { L"結果", kViewResult },		  { L"流速", kViewVelocity },   { L"圧力", kViewPressure }, { L"流れマップ", kViewFlowMap },
								{ L"障害物", kViewObstacle }, { L"キャッシュの状態", kViewCache }, { nullptr, 0 } };
Item g_order_list[] = { { L"前から", kOrderForward },	 { L"後ろから", kOrderBackward }, { L"ランダム", kOrderRandom },
						{ L"中央から", kOrderCenter }, { L"外側から", kOrderOutside },   { nullptr, 0 } };

// 項目の初期値（ItemInfo::initial）
double initial_of(const FILTER_ITEM_TRACK& i) { return i.value; }
double initial_of(const FILTER_ITEM_SELECT& i) { return i.value; }
double initial_of(const FILTER_ITEM_CHECK& i) { return i.value ? 1.0 : 0.0; }
double initial_of(const FILTER_ITEM_COLOR& i) {
	const PIXEL_RGBA c = i.value.get_color();
	return c.r * 65536.0 + c.g * 256.0 + c.b;
}
template <typename T>
double initial_of(const T&) { return 0.0; }

// 項目を並べる。作った項目はプロセスの終わりまで残す（本体がポインタを持ち続けるため）
class Builder {
public:
	explicit Builder(ItemSet& set) : set_(set) {}

	// 名前をプロセスの終わりまで残す
	LPCWSTR name(const std::wstring& s) {
		names_.push_back(s);
		return names_.back().c_str();
	}
	template <typename T, typename... Args>
	T* add(Args&&... args) {
		T* p = new T(std::forward<Args>(args)...);
		list_.push_back(p);
		return p;
	}

	// グループ。中の項目の名前には「グループの名前::」が付く（「基本」だけは付けない）
	void group(const std::wstring& title, bool open = false) {
		add<FILTER_ITEM_GROUP>(name(title), open);
		part_.clear();
		group_ = title;
		prefix_ = open ? L"" : title + L"::";
	}
	// 数で増える物の区切り。中の項目の名前には「区切りの名前::」が付く
	void separator(const std::wstring& title) {
		LPCWSTR n = name(title);
		add<FILTER_ITEM_SEPARATOR>(n);
		prefix_ = title + L"::";
		part_ = { n };
	}
	// グループの最後の「初期値に戻す」
	void end_group() {
		add<FILTER_ITEM_BUTTON>(name(group_ + L"::初期値に戻す"), &buttons::on_reset_group);
	}
	void button(LPCWSTR n, void (*callback)(EDIT_SECTION*, OBJECT_HANDLE, LPCWSTR, LPCWSTR)) { add<FILTER_ITEM_BUTTON>(name(prefix_ + n), callback); }

	FILTER_ITEM_TRACK* track(Use use, LPCWSTR n, double value, double s, double e, double step = 0.1, LPCWSTR zero_display = nullptr) {
		return put<FILTER_ITEM_TRACK>(ItemInfo::kTrack, use, n, value, s, e, step, zero_display);
	}
	FILTER_ITEM_SELECT* select(Use use, LPCWSTR n, int value, Item* list) { return put<FILTER_ITEM_SELECT>(ItemInfo::kSelect, use, n, value, list); }
	FILTER_ITEM_CHECK* check(Use use, LPCWSTR n, bool value) { return put<FILTER_ITEM_CHECK>(ItemInfo::kCheck, use, n, value); }
	FILTER_ITEM_COLOR* color(Use use, LPCWSTR n, int code) { return put<FILTER_ITEM_COLOR>(ItemInfo::kColor, use, n, 0, PIXEL_RGBA::FROM_CODE(code)); }
	// 値を持つ項目
	template <typename T, typename... Args>
	T* put(ItemInfo::Type type, Use use, LPCWSTR n, Args&&... args) {
		LPCWSTR full = name(prefix_ + n);
		T* p = add<T>(full, std::forward<Args>(args)...);
		set_.infos.push_back({ type, p, full, use, initial_of(*p) });
		if (!part_.empty()) part_.push_back(full);
		return p;
	}

	void hide(LPCWSTR target, LPCWSTR condition, Op op, int value) { rules_.push_back({ target, condition, op, value }); }
	// condition が allowed のどれかのときだけ targets を出す。
	// 同じ項目のルールは、どれか1つでも満たせば隠れる（AutoFillの実機）ので、allowed 以外の選択肢ごとに隠すルールを付ける
	template <typename... T>
	void show_if(const FILTER_ITEM_SELECT* condition, std::initializer_list<int> allowed, const T*... targets) {
		for (LPCWSTR target : { targets->name... }) {
			if (allowed.size() == 1) {
				hide(target, condition->name, Op::NOT_EQUAL, *allowed.begin());
				continue;
			}
			for (const Item* i = condition->list; i->name; i++)
				if (std::find(allowed.begin(), allowed.end(), i->value) == allowed.end()) hide(target, condition->name, Op::EQUAL, i->value);
		}
	}
	// 今の区切りと、その中の項目を、数が k より小さいとき隠す
	void show_part_from(const FILTER_ITEM_SELECT* count, int k) {
		for (LPCWSTR target : part_) hide(target, count->name, Op::LESS, k);
	}

	void finish() {
		// 非表示のルールは最後にまとめて並べる
		for (const auto& r : rules_) add<FILTER_ITEM_HIDE_RULE>(r.target, r.condition, r.op, r.value);
		set_.count = static_cast<int>(list_.size());
		list_.push_back(nullptr);
		set_.list = list_.data();
	}

private:
	struct Rule {
		LPCWSTR target;
		LPCWSTR condition;
		Op op;
		int value;
	};
	ItemSet& set_;
	std::deque<std::wstring> names_;
	std::vector<void*> list_;
	std::vector<Rule> rules_;
	std::vector<LPCWSTR> part_;	 // 今の区切りと、その中の項目
	std::wstring group_, prefix_;
};

//----------------------------------------------------------------------
// 「流体」と「流体化」で同じグループ

void build_motion(Builder& b, CommonItems& it) {
	b.group(L"動き");
	it.up_direction = b.track(Use::Sim, L"上の向き", -90.0, -kAngle, kAngle);
	it.weight = b.track(Use::Sim, L"重さ", 0.0, -1000.0, 1000.0);
	it.wind = b.track(Use::Sim, L"風", 0.0, 0.0, 5000.0);
	it.wind_direction = b.track(Use::Sim, L"風の向き", 0.0, -kAngle, kAngle);
	it.viscosity = b.track(Use::Sim, L"粘り", 0.0, 0.0, 100.0);
	it.diffusion = b.track(Use::Sim, L"広がり", 0.0, 0.0, 100.0);
	it.cooling = b.track(Use::Sim, L"冷める時間", 2.0, 0.0, 60.0, 0.01, L"冷めない");
	it.damping = b.track(Use::Sim, L"止まる時間", 0.0, 0.0, 60.0, 0.01, L"止まらない");
	b.end_group();

	b.group(L"乱流");
	it.turb_size = b.track(Use::Sim, L"大きさ", 200.0, 10.0, 2000.0);
	it.turb_change = b.track(Use::Sim, L"変化", 100.0, 0.0, 1000.0);
	it.turb_detail = b.track(Use::Sim, L"細かさ", 3.0, 1.0, 5.0, 1.0);
	it.turb_inside = b.check(Use::Sim, L"煙の中だけ", true);
	it.turb_seed = b.track(Use::Sim, L"シード", 0.0, 0.0, kSeedMax, 1.0);
	b.end_group();
}

void build_forces(Builder& b, CommonItems& it) {
	b.group(L"力の場");
	it.force_count = b.select(Use::Sim, L"数", 0, g_count_list);
	for (int k = 1; k <= kMaxForces; k++) {
		auto& f = it.force[k - 1];
		b.separator(L"力の場" + std::to_wstring(k));
		f.kind = b.select(Use::Sim, L"種類", kForceSwirl, g_force_list);
		f.x = b.track(Use::Sim, L"X", 0.0, -kPos, kPos);
		f.y = b.track(Use::Sim, L"Y", 0.0, -kPos, kPos);
		f.size = b.track(Use::Sim, L"大きさ", 300.0, 1.0, 10000.0);
		f.strength = b.track(Use::Sim, L"強さ", 100.0, -1000.0, 1000.0);
		f.direction = b.track(Use::Sim, L"向き", 0.0, -kAngle, kAngle);
		f.blur = b.track(Use::Sim, L"ぼかし", 50.0, 0.0, 100.0);
		b.show_if(f.kind, { kForceWind }, f.direction);
		b.show_part_from(it.force_count, k);
	}
	b.end_group();
}

void build_obstacles(Builder& b, CommonItems& it) {
	b.group(L"障害物");
	it.obstacle_count = b.select(Use::Sim, L"数", 0, g_count_list);
	for (int k = 1; k <= kMaxObstacles; k++) {
		auto& o = it.obstacle[k - 1];
		b.separator(L"障害物" + std::to_wstring(k));
		o.kind = b.select(Use::Sim, L"種類", kObstacleCircle, g_obstacle_list);
		o.layer = b.track(Use::Sim, L"レイヤー", 0.0, 0.0, 1000.0, 1.0, L"なし");
		o.channel = b.select(Use::Sim, L"使う値", kChannelAlpha, g_obstacle_channel_list);
		o.invert = b.check(Use::Sim, L"反転", false);
		o.x = b.track(Use::Sim, L"X", 0.0, -kPos, kPos);
		o.y = b.track(Use::Sim, L"Y", 0.0, -kPos, kPos);
		o.size = b.track(Use::Sim, L"大きさ", 150.0, 1.0, 5000.0);
		o.width = b.track(Use::Sim, L"幅", 300.0, 1.0, 10000.0);
		o.height = b.track(Use::Sim, L"高さ", 60.0, 1.0, 10000.0);
		o.angle = b.track(Use::Sim, L"角度", 0.0, -kAngle, kAngle);
		o.slip = b.track(Use::Sim, L"すべり", 100.0, 0.0, 100.0);
		b.show_if(o.kind, { kObstacleLayer }, o.layer, o.channel, o.invert);
		b.show_if(o.kind, { kObstacleCircle, kObstacleBox }, o.x, o.y);
		b.show_if(o.kind, { kObstacleCircle }, o.size);
		b.show_if(o.kind, { kObstacleBox }, o.width, o.height, o.angle);
		b.show_part_from(it.obstacle_count, k);
	}
	b.end_group();
}

void build_borders(Builder& b, CommonItems& it) {
	b.group(L"画面の端");
	it.border_top = b.select(Use::Sim, L"上", kBorderOpen, g_border_list);
	it.border_bottom = b.select(Use::Sim, L"下", kBorderOpen, g_border_list);
	it.border_left = b.select(Use::Sim, L"左", kBorderOpen, g_border_list);
	it.border_right = b.select(Use::Sim, L"右", kBorderOpen, g_border_list);
	b.end_group();
}

void build_quality(Builder& b, CommonItems& it) {
	b.group(L"品質");
	it.sim_size = b.select(Use::Sim, L"計算解像度", kSimHalf, g_sim_size_list);
	it.color_size = b.select(Use::Sim, L"色の解像度", kColorFull, g_color_size_list);
	it.substeps = b.select(Use::Sim, L"1フレームの分割", 0, g_substeps_list);
	it.quality = b.select(Use::Sim, L"計算の質", kQualityStandard, g_quality_list);
	it.save_size = b.select(Use::Sim, L"書き出し", kSaveSame, g_save_size_list);
	it.wait = b.track(Use::None, L"待つ時間", 2.0, 0.1, 60.0, 0.01);
	it.checkpoint = b.track(Use::None, L"控えの間隔", 0.0, 0.0, 300.0, 1.0, L"自動");
	it.vram_limit = b.track(Use::None, L"VRAMの上限", 1.0, 0.1, 64.0);
	it.memory_limit = b.track(Use::None, L"メモリの上限", 4.0, 0.0, 256.0);
	it.use_disk = b.check(Use::None, L"ディスクに置く", false);
	b.button(L"事前計算", &buttons::on_precompute);
	b.button(L"キャッシュを消す", &buttons::on_clear_cache);
	b.end_group();
}

//----------------------------------------------------------------------
// 流体

struct Fluid {
	FluidItems items{};
	ItemSet set;
	Builder b{ set };

	Fluid() {
		auto& it = items;
		b.group(L"プリセット");
		it.preset = b.select(Use::None, L"プリセット", kPresetSmoke, g_preset_list);
		b.button(L"適用", &buttons::on_apply_preset);

		b.group(L"基本", true);
		it.kind = b.select(Use::Sim, L"種類", kSmoke, g_kind_list);	 // 炎との切り替えだけが計算に効く
		it.source_count = b.select(Use::Sim, L"発生源の数", 1, g_source_count_list);
		it.buoyancy = b.track(Use::Sim, L"上がる力", 100.0, -1000.0, 1000.0);
		it.swirl = b.track(Use::Sim, L"渦", 20.0, 0.0, 100.0);
		it.turbulence = b.track(Use::Sim, L"乱れ", 15.0, 0.0, 100.0);
		it.fade = b.track(Use::Sim, L"消える時間", 4.0, 0.0, 60.0, 0.01, L"消えない");
		it.density = b.track(Use::Look, L"濃さ", 100.0, 0.0, 1000.0);
		it.speed = b.track(Use::Sim, L"速さ", 100.0, 0.0, 400.0);
		it.preroll = b.track(Use::Sim, L"始まる前", 1.0, 0.0, 30.0, 0.01);
		it.view = b.select(Use::Look, L"表示", kViewResult, g_view_list);
		b.end_group();

		build_sources();
		build_motion(b, it);
		build_forces(b, it);
		build_obstacles(b, it);
		build_borders(b, it);
		build_look();
		build_extra();
		build_quality(b, it);
		b.finish();
	}

	void build_sources() {
		auto& it = items;
		struct Default {
			double x, y;
			int color;
		};
		constexpr Default defaults[kMaxSources] = { { 0, 300, 0xffffff }, { -300, 300, 0x2060ff }, { 300, 300, 0xffd020 }, { 0, -300, 0xff3020 } };
		b.group(L"発生源");
		for (int k = 1; k <= kMaxSources; k++) {
			auto& s = it.source[k - 1];
			const auto& d = defaults[k - 1];
			b.separator(L"発生源" + std::to_wstring(k));
			s.kind = b.select(Use::Sim, L"種類", kSourcePoint, g_source_kind_list);
			s.x = b.track(Use::Sim, L"X", d.x, -kPos, kPos);
			s.y = b.track(Use::Sim, L"Y", d.y, -kPos, kPos);
			s.x2 = b.track(Use::Sim, L"終点X", 200.0, -kPos, kPos);
			s.y2 = b.track(Use::Sim, L"終点Y", 300.0, -kPos, kPos);
			s.size = b.track(Use::Sim, L"大きさ", 40.0, 1.0, 5000.0);
			s.width = b.track(Use::Sim, L"幅", 200.0, 1.0, 10000.0);
			s.height = b.track(Use::Sim, L"高さ", 40.0, 1.0, 10000.0);
			s.angle = b.track(Use::Sim, L"角度", 0.0, -kAngle, kAngle);
			s.edge = b.select(Use::Sim, L"辺", kEdgeBottom, g_edge_list);
			s.layer = b.track(Use::Sim, L"レイヤー", 0.0, 0.0, 1000.0, 1.0, L"なし");
			s.channel = b.select(Use::Sim, L"使う値", kChannelAlpha, g_source_channel_list);
			s.color = b.color(Use::Look, L"色", d.color);
			s.smoke = b.track(Use::Sim, L"煙", 100.0, 0.0, 1000.0);
			s.heat = b.track(Use::Sim, L"熱", 100.0, 0.0, 1000.0);
			s.fuel = b.track(Use::Sim, L"燃料", 100.0, 0.0, 1000.0);
			s.speed = b.track(Use::Sim, L"勢い", 60.0, 0.0, 5000.0);
			s.direction = b.track(Use::Sim, L"向き", -90.0, -kAngle, kAngle);
			s.radial = b.track(Use::Sim, L"放射", 0.0, -5000.0, 5000.0);
			s.inherit = b.track(Use::Sim, L"動きを伝える", 100.0, 0.0, 400.0);
			s.timing = b.select(Use::Sim, L"出し方", kTimingAlways, g_timing_list);
			s.start = b.track(Use::Sim, L"開始", 0.0, 0.0, 600.0, 0.01);
			s.end = b.track(Use::Sim, L"終了", 0.0, 0.0, 600.0, 0.01, L"最後まで");
			s.interval = b.track(Use::Sim, L"間隔", 1.0, 0.01, 60.0, 0.01);
			s.length = b.track(Use::Sim, L"長さ", 0.1, 0.01, 60.0, 0.01);
			s.blur = b.track(Use::Sim, L"ぼかし", 20.0, 0.0, 1000.0);
			s.noise = b.track(Use::Sim, L"ムラ", 30.0, 0.0, 100.0);
			s.noise_size = b.track(Use::Sim, L"ムラの大きさ", 60.0, 1.0, 2000.0);

			b.show_if(s.kind, { kSourcePoint, kSourceLine, kSourceCircle, kSourceBox }, s.x, s.y);
			b.show_if(s.kind, { kSourceLine }, s.x2, s.y2);
			b.show_if(s.kind, { kSourcePoint, kSourceLine, kSourceCircle }, s.size);
			b.show_if(s.kind, { kSourceBox }, s.width, s.height, s.angle);
			b.show_if(s.kind, { kSourceEdge }, s.edge);
			b.show_if(s.kind, { kSourceLayer }, s.layer, s.channel);
			b.show_if(it.kind, { kFire }, s.fuel);
			b.show_if(s.timing, { kTimingAlways, kTimingInterval }, s.end);
			b.show_if(s.timing, { kTimingInterval }, s.interval);
			b.show_if(s.timing, { kTimingOnce, kTimingInterval }, s.length);
			b.show_part_from(it.source_count, k);
		}
		b.end_group();
	}

	void build_look() {
		auto& it = items;
		b.group(L"色");
		it.paint = b.select(Use::Look, L"塗り方", kPaintSource, g_paint_list);
		it.gradient = b.put<FILTER_ITEM_COLOR_LIST<kGradientColors>>(ItemInfo::kColorList, Use::Look, L"グラデーション", FILTER_ITEM_COLOR_LIST_FLAG::USE_POSITION,
																	 PIXEL_RGBA::FROM_CODE(0x000000), PIXEL_RGBA::FROM_CODE(0x808080),
																	 PIXEL_RGBA::FROM_CODE(0xffffff));
		it.gradient->value[1].position = 5000;	// 位置は 0〜10000（ヘッダーの VALUE）
		it.gradient->value[2].position = 10000;
		it.gradient_width = b.track(Use::Look, L"幅", 100.0, 1.0, 1000.0);
		b.show_if(it.paint, { kPaintDensity, kPaintHeat, kPaintSpeed }, it.gradient, it.gradient_width);
		b.end_group();

		b.group(L"光と影");
		it.contrast = b.track(Use::Look, L"コントラスト", 100.0, 0.0, 400.0);
		it.softness = b.track(Use::Look, L"縁の柔らかさ", 50.0, 0.0, 100.0);
		it.shadow = b.track(Use::Look, L"影の濃さ", 50.0, 0.0, 100.0);
		it.shadow_color = b.color(Use::Look, L"影の色", 0x202838);
		it.light_direction = b.track(Use::Look, L"ライトの向き", -60.0, -kAngle, kAngle);
		it.light_color = b.color(Use::Look, L"ライトの色", 0xffffff);
		it.light_strength = b.track(Use::Look, L"ライトの強さ", 100.0, 0.0, 1000.0);
		it.relief = b.track(Use::Look, L"立体感", 30.0, 0.0, 100.0);
		b.show_if(it.kind, { kSmoke, kFire }, it.contrast, it.softness, it.shadow, it.shadow_color, it.light_direction, it.light_color, it.light_strength,
				  it.relief);
		b.end_group();

		b.group(L"インク");
		it.absorb = b.track(Use::Look, L"吸収", 100.0, 0.0, 400.0);
		it.bleed = b.track(Use::Look, L"にじみ", 20.0, 0.0, 100.0);
		it.pool = b.track(Use::Look, L"縁のたまり", 20.0, 0.0, 100.0);
		b.show_if(it.kind, { kInk, kPaint }, it.absorb, it.bleed, it.pool);
		b.end_group();

		b.group(L"炎");
		it.ignition = b.track(Use::Sim, L"発火温度", 20.0, 0.0, 100.0);
		it.burn_speed = b.track(Use::Sim, L"燃える速さ", 100.0, 1.0, 1000.0);
		it.burn_heat = b.track(Use::Sim, L"熱さ", 100.0, 0.0, 1000.0);
		it.expansion = b.track(Use::Sim, L"膨らみ", 100.0, 0.0, 1000.0);
		it.burn_smoke = b.track(Use::Sim, L"煙の量", 50.0, 0.0, 1000.0);
		it.fire_brightness = b.track(Use::Look, L"明るさ", 100.0, 0.0, 1000.0);
		it.core_color = b.color(Use::Look, L"芯の色", 0xfff0c0);
		it.sparks = b.track(Use::Sim, L"火の粉", 0.0, 0.0, 100.0);
		it.haze = b.track(Use::Look, L"かげろう", 0.0, 0.0, 100.0);
		b.show_if(it.kind, { kFire }, it.ignition, it.burn_speed, it.burn_heat, it.expansion, it.burn_smoke, it.fire_brightness, it.core_color, it.sparks,
				  it.haze);
		b.end_group();

		b.group(L"仕上げ");
		it.exposure = b.track(Use::Look, L"露出", 1.0, 0.01, 100.0, 0.01);
		it.glow = b.track(Use::Look, L"光のにじみ", 0.0, 0.0, 1000.0);
		it.glow_size = b.track(Use::Look, L"にじみの広さ", 40.0, 1.0, 500.0);
		it.motion_blur = b.track(Use::Look, L"モーションブラー", 0.0, 0.0, 400.0);
		it.detail = b.track(Use::Look, L"細部", 0.0, 0.0, 100.0);
		it.detail_size = b.track(Use::Look, L"細部の大きさ", 30.0, 1.0, 500.0);
		it.output = b.select(Use::Look, L"出力", kOutputImage, g_output_list);
		b.end_group();
	}

	void build_extra() {
		auto& it = items;
		b.group(L"煙からロゴ");
		it.target_layer = b.track(Use::Sim, L"目標のレイヤー", 0.0, 0.0, 1000.0, 1.0, L"なし");
		it.target_strength = b.track(Use::Sim, L"集まる強さ", 0.0, 0.0, 100.0);
		it.target_sharpness = b.track(Use::Sim, L"くっきり", 50.0, 0.0, 100.0);
		b.end_group();

		b.group(L"音とテンポ");
		it.react = b.select(Use::Sim, L"反応する物", kReactNone, g_react_list);
		it.sound_file = b.put<FILTER_ITEM_FILE>(ItemInfo::kFile, Use::Sim, L"ファイル", L"",
												L"音声ファイル (*.wav;*.mp3;*.mp4;*.m4a;*.aac;*.flac;*.ogg)\0*.wav;*.mp3;*.mp4;*.m4a;*.aac;*.flac;*.ogg\0"
												L"すべてのファイル (*.*)\0*.*\0");
		it.band = b.select(Use::Sim, L"音域", kBandLow, g_band_list);
		it.beat = b.select(Use::Sim, L"拍", kBeat1, g_beat_list);
		it.react_offset = b.track(Use::Sim, L"ずらす", 0.0, -60.0, 60.0, 0.01);
		it.react_burst = b.track(Use::Sim, L"噴き出し", 100.0, 0.0, 1000.0);
		it.react_swirl = b.track(Use::Sim, L"渦", 0.0, 0.0, 1000.0);
		it.react_brightness = b.track(Use::Look, L"明るさ", 0.0, 0.0, 1000.0);
		b.show_if(it.react, { kReactSound }, it.sound_file, it.band);
		b.show_if(it.react, { kReactTempo }, it.beat);
		b.show_if(it.react, { kReactSound, kReactTempo }, it.react_offset, it.react_burst, it.react_swirl, it.react_brightness);
		b.end_group();

		b.group(L"ループ");
		it.loop = b.check(Use::Look, L"ループ", false);
		it.loop_blend = b.track(Use::Look, L"つなぎ", 2.0, 0.1, 60.0, 0.01);
		b.hide(it.loop_blend->name, it.loop->name, Op::EQUAL, 0);
		b.end_group();
	}
};

//----------------------------------------------------------------------
// 流体化

struct Fluidize {
	FluidizeItems items{};
	ItemSet set;
	Builder b{ set };

	Fluidize() {
		auto& it = items;
		b.group(L"基本", true);
		it.kind = b.select(Use::Sim, L"種類", kMelt, g_fluidize_kind_list);
		it.strength = b.track(Use::Sim, L"強さ", 100.0, 0.0, 1000.0);
		it.swirl = b.track(Use::Sim, L"渦", 20.0, 0.0, 100.0);
		it.turbulence = b.track(Use::Sim, L"乱れ", 30.0, 0.0, 100.0);
		it.speed = b.track(Use::Sim, L"速さ", 100.0, 0.0, 400.0);
		it.start = b.track(Use::Sim, L"開始", 0.0, 0.0, 600.0, 0.01);
		it.restore = b.track(Use::Look, L"復元度", 0.0, 0.0, 100.0);
		it.range = b.select(Use::Sim, L"範囲", kRangeScreen, g_range_list);
		it.margin = b.track(Use::Sim, L"余白", 200.0, 0.0, 4000.0);
		it.view = b.select(Use::Look, L"表示", kViewResult, g_fluidize_view_list);
		b.show_if(it.range, { kRangeImage }, it.margin);
		b.end_group();

		b.group(L"絵");
		it.fade = b.track(Use::Sim, L"薄くなる時間", 0.0, 0.0, 60.0, 0.01, L"薄くならない");
		it.emit = b.check(Use::Sim, L"絵を出し続ける", false);
		it.bleed = b.track(Use::Look, L"にじみ", 0.0, 0.0, 100.0);
		b.end_group();

		b.group(L"文字ごと");
		it.char_delay = b.track(Use::Sim, L"遅延", 0.0, 0.0, 10.0, 0.01);
		it.char_order = b.select(Use::Sim, L"順番", kOrderForward, g_order_list);
		it.char_seed = b.track(Use::Sim, L"シード", 0.0, 0.0, kSeedMax, 1.0);
		b.show_if(it.char_order, { kOrderRandom }, it.char_seed);
		b.end_group();

		build_motion(b, it);
		build_forces(b, it);
		build_obstacles(b, it);
		build_borders(b, it);
		build_quality(b, it);
		b.finish();
	}
};

Fluid& fluid_state() {
	static Fluid* s = new Fluid();	// 本体が終わりまで使うので、消さない
	return *s;
}
Fluidize& fluidize_state() {
	static Fluidize* s = new Fluidize();
	return *s;
}

} // namespace

const FluidItems& fluid() { return fluid_state().items; }
const FluidizeItems& fluidize() { return fluidize_state().items; }
const ItemSet& fluid_set() { return fluid_state().set; }
const ItemSet& fluidize_set() { return fluidize_state().set; }

const EffectItems& fluid_effect() {
	static const EffectItems items{ L"流体", fluid(), fluid().view, &fluid(), nullptr };
	return items;
}
const EffectItems& fluidize_effect() {
	static const EffectItems items{ L"流体化", fluidize(), fluidize().view, nullptr, &fluidize() };
	return items;
}

} // namespace f2d::ui

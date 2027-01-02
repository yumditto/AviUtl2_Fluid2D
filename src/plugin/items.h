// 設定項目の定義（docs/02_設定項目.md と対応。tests/check_items_doc.py が表と照らし合わせる）
#pragma once
#include <vector>

#include "core/params.h"
#include "sdk.h"

namespace f2d::ui {

constexpr int kGradientColors = 8;

// 選択肢の値（保存されるので、公開後は変えない）
enum Kind { kSmoke = 0, kFire = 1, kInk = 2, kPaint = 3 };
// まだ作っていない物もある（presets.cpp）
enum Preset { kPresetSmoke = 0, kPresetIncense, kPresetFire, kPresetBlast, kPresetInk, kPresetPaint, kPresetAurora, kPresetFog, kPresetMagic, kPresetLogo };
enum View {
	kViewResult = 0, kViewVelocity = 1, kViewPressure = 2, kViewHeat = 3, kViewObstacle = 4, kViewSource = 5, kViewCache = 6, kViewFlowMap = 7
};
enum SourceKind { kSourcePoint = 0, kSourceLine, kSourceCircle, kSourceBox, kSourceEdge, kSourceLayer };
enum Edge { kEdgeBottom = 0, kEdgeTop, kEdgeLeft, kEdgeRight };
enum Channel { kChannelAlpha = 0, kChannelLuma = 1, kChannelColor = 2 };
enum Timing { kTimingAlways = 0, kTimingOnce = 1, kTimingInterval = 2 };
enum ForceKind { kForcePull = 0, kForcePush, kForceSwirl, kForceWind };
enum ObstacleKind { kObstacleLayer = 0, kObstacleCircle, kObstacleBox };
enum Border { kBorderOpen = 0, kBorderWall = 1, kBorderLoop = 2 };
enum Paint { kPaintSource = 0, kPaintDensity, kPaintHeat, kPaintSpeed, kPaintBlackBody };
enum Output { kOutputImage = 0, kOutputVelocity = 1 };
enum React { kReactNone = 0, kReactSound = 1, kReactTempo = 2 };
enum Band { kBandAll = 0, kBandLow, kBandMiddle, kBandHigh };
enum Beat { kBeat1 = 0, kBeat2, kBeatBar };
enum SimSize { kSimQuarter = 0, kSimHalf, kSimFull, kSimDouble };
enum ColorSize { kColorHalf = 0, kColorFull, kColorDouble };
enum Quality { kQualityStandard = 0, kQualityHigh = 1 };
enum SaveSize { kSaveSame = 0, kSaveFull, kSaveDouble };
enum FluidizeKind { kMelt = 0, kFlow = 1, kBurn = 2 };
enum Range { kRangeScreen = 0, kRangeImage = 1 };
enum CharOrder { kOrderForward = 0, kOrderBackward, kOrderRandom, kOrderCenter, kOrderOutside };

// 効く所：変えたとき流れを計算し直す（Sim）、見た目だけ（Look）、どちらでもない（None）
enum class Use { None, Look, Sim };

struct ItemInfo {
	enum Type { kTrack, kCheck, kSelect, kColor, kColorList, kFile };
	Type type;
	void* item;
	LPCWSTR name;
	Use use;
	double initial;	 // 初期値。選択は選択肢の値、色は 0xRRGGBB。色リストとファイルでは使わない
};

struct ItemSet {
	void** list = nullptr;		  // FILTER_PLUGIN_TABLE::items に渡す
	int count = 0;				  // 区切り・非表示のルールも入れた数
	std::vector<ItemInfo> infos;  // 値を持つ項目
};

struct SourceItems {
	FILTER_ITEM_SELECT* kind;
	FILTER_ITEM_TRACK *x, *y, *x2, *y2, *size, *width, *height, *angle;
	FILTER_ITEM_SELECT* edge;
	FILTER_ITEM_TRACK* layer;
	FILTER_ITEM_SELECT* channel;
	FILTER_ITEM_COLOR* color;
	FILTER_ITEM_TRACK *smoke, *heat, *fuel, *speed, *direction, *radial, *inherit;
	FILTER_ITEM_SELECT* timing;
	FILTER_ITEM_TRACK *start, *end, *interval, *length, *blur, *noise, *noise_size;
};

struct ForceItems {
	FILTER_ITEM_SELECT* kind;
	FILTER_ITEM_TRACK *x, *y, *size, *strength, *direction, *blur;
};

struct ObstacleItems {
	FILTER_ITEM_SELECT* kind;
	FILTER_ITEM_TRACK* layer;
	FILTER_ITEM_SELECT* channel;
	FILTER_ITEM_CHECK* invert;
	FILTER_ITEM_TRACK *x, *y, *size, *width, *height, *angle, *slip;
};

// 「流体」と「流体化」で同じ項目
struct CommonItems {
	// 動き
	FILTER_ITEM_TRACK *up_direction, *weight, *wind, *wind_direction, *viscosity, *diffusion, *cooling, *damping;
	// 乱流
	FILTER_ITEM_TRACK *turb_size, *turb_change, *turb_detail;
	FILTER_ITEM_CHECK* turb_inside;
	FILTER_ITEM_TRACK* turb_seed;
	// 力の場
	FILTER_ITEM_SELECT* force_count;
	ForceItems force[kMaxForces];
	// 障害物
	FILTER_ITEM_SELECT* obstacle_count;
	ObstacleItems obstacle[kMaxObstacles];
	// 画面の端
	FILTER_ITEM_SELECT *border_top, *border_bottom, *border_left, *border_right;
	// 品質
	FILTER_ITEM_SELECT *sim_size, *color_size, *substeps, *quality, *save_size;
	FILTER_ITEM_TRACK *wait, *checkpoint, *vram_limit, *memory_limit;
	FILTER_ITEM_CHECK* use_disk;
};

struct FluidItems : CommonItems {
	FILTER_ITEM_SELECT* preset;
	// 基本
	FILTER_ITEM_SELECT *kind, *source_count;
	FILTER_ITEM_TRACK *buoyancy, *swirl, *turbulence, *fade, *density, *speed, *preroll;
	FILTER_ITEM_SELECT* view;
	SourceItems source[kMaxSources];
	// 色
	FILTER_ITEM_SELECT* paint;
	FILTER_ITEM_COLOR_LIST<kGradientColors>* gradient;
	FILTER_ITEM_TRACK* gradient_width;
	// 光と影
	FILTER_ITEM_TRACK *contrast, *softness, *shadow;
	FILTER_ITEM_COLOR* shadow_color;
	FILTER_ITEM_TRACK* light_direction;
	FILTER_ITEM_COLOR* light_color;
	FILTER_ITEM_TRACK *light_strength, *relief;
	// インク
	FILTER_ITEM_TRACK *absorb, *bleed, *pool;
	// 炎
	FILTER_ITEM_TRACK *ignition, *burn_speed, *burn_heat, *expansion, *burn_smoke, *fire_brightness;
	FILTER_ITEM_COLOR* core_color;
	FILTER_ITEM_TRACK *sparks, *haze;
	// 仕上げ
	FILTER_ITEM_TRACK *exposure, *glow, *glow_size, *motion_blur, *detail, *detail_size;
	FILTER_ITEM_SELECT* output;
	// 煙からロゴ
	FILTER_ITEM_TRACK *target_layer, *target_strength, *target_sharpness;
	// 音とテンポ
	FILTER_ITEM_SELECT* react;
	FILTER_ITEM_FILE* sound_file;
	FILTER_ITEM_SELECT *band, *beat;
	FILTER_ITEM_TRACK *react_offset, *react_burst, *react_swirl, *react_brightness;
	// ループ
	FILTER_ITEM_CHECK* loop;
	FILTER_ITEM_TRACK* loop_blend;
};

struct FluidizeItems : CommonItems {
	// 基本
	FILTER_ITEM_SELECT* kind;
	FILTER_ITEM_TRACK *strength, *swirl, *turbulence, *speed, *start, *restore;
	FILTER_ITEM_SELECT* range;
	FILTER_ITEM_TRACK* margin;
	FILTER_ITEM_SELECT* view;
	// 絵
	FILTER_ITEM_TRACK* fade;
	FILTER_ITEM_CHECK* emit;
	FILTER_ITEM_TRACK* bleed;
	// 文字ごと
	FILTER_ITEM_TRACK* char_delay;
	FILTER_ITEM_SELECT* char_order;
	FILTER_ITEM_TRACK* char_seed;
};

// 最初に呼んだときに作る。値は func_proc_video の間だけ、描いているオブジェクトの物になる
const FluidItems& fluid();
const FluidizeItems& fluidize();
const ItemSet& fluid_set();
const ItemSet& fluidize_set();

// 2つの効果のどちらでも使う物が読む項目
struct EffectItems {
	LPCWSTR name;				 // 効果の名前
	const CommonItems& common;
	const FILTER_ITEM_SELECT* view;
	const FluidItems* fluid;		// 「流体」でなければ nullptr
	const FluidizeItems* fluidize;	// 「流体化」でなければ nullptr
};
const EffectItems& fluid_effect();
const EffectItems& fluidize_effect();

} // namespace f2d::ui

#include "history.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/sheet.h"
#include "core/stepping.h"
#include "log.h"

namespace f2d {

namespace {

// フレームごとに読む項目と、入れる場所。unit は、画面の値のいくつが1か
struct Track {
	const FILTER_ITEM_TRACK* item;
	double unit;
	double FrameParams::*value;	 // これか、index 番目の発生源の part か、障害物の side か、力の場の pull か、「流体化」の sheet に入れる
	size_t index = 0;
	float SourceParams::*part = nullptr;
	float ObstacleParams::*side = nullptr;
	float ForceParams::*pull = nullptr;
	float SheetParams::*sheet = nullptr;

	void put(FrameParams& p, double v) const {
		if (part) p.sources[index].*part = static_cast<float>(v / unit);
		else if (side) p.obstacles[index].*side = static_cast<float>(v / unit);
		else if (pull) p.forces[index].*pull = static_cast<float>(v / unit);
		else if (sheet) p.sheet.*sheet = static_cast<float>(v / unit);
		else p.*value = v / unit;
	}
};

// 使うレイヤーの、0からの番号。なければ -1。自分のレイヤーは使えない
int other_layer(const FILTER_ITEM_TRACK* item, const OBJECT_INFO& object) {
	const int layer = static_cast<int>(item->value) - 1;
	return layer != object.layer && layer != object.effect_layer ? layer : -1;
}
int source_layer(const ui::SourceItems& items, const OBJECT_INFO& object) { return items.kind->value == ui::kSourceLayer ? other_layer(items.layer, object) : -1; }
int obstacle_layer(const ui::ObstacleItems& items, const OBJECT_INFO& object) { return items.kind->value == ui::kObstacleLayer ? other_layer(items.layer, object) : -1; }

SourceKind source_kind(int choice) {
	switch (choice) {
	case ui::kSourcePoint: return SourceKind::Point;
	case ui::kSourceLine: return SourceKind::Line;
	case ui::kSourceCircle: return SourceKind::Ring;
	case ui::kSourceBox: return SourceKind::Box;
	case ui::kSourceEdge: return SourceKind::Edge;
	case ui::kSourceLayer: return SourceKind::Layer;
	default: return SourceKind::None;
	}
}
Edge source_edge(int choice) {
	switch (choice) {
	case ui::kEdgeTop: return Edge::Top;
	case ui::kEdgeLeft: return Edge::Left;
	case ui::kEdgeRight: return Edge::Right;
	default: return Edge::Bottom;
	}
}
ForceKind force_kind(int choice) {
	switch (choice) {
	case ui::kForcePull: return ForceKind::Pull;
	case ui::kForcePush: return ForceKind::Push;
	case ui::kForceSwirl: return ForceKind::Swirl;
	case ui::kForceWind: return ForceKind::Wind;
	default: return ForceKind::None;
	}
}
Timing source_timing(int choice) { return choice == ui::kTimingOnce ? Timing::Once : choice == ui::kTimingInterval ? Timing::Interval : Timing::Always; }
Border border(int choice) { return choice == ui::kBorderWall ? Border::Wall : choice == ui::kBorderLoop ? Border::Loop : Border::Open; }

// 今の選び方で計算に効く項目だけを並べ、選ぶだけの値は base に入れる
// 使っていない項目（隠れている物）は初期値のままにするので、変えても計算し直さない
void use_sources(const ui::FluidItems& ui, std::vector<Track>& list, FrameParams& base, const OBJECT_INFO& object) {
	for (int k = 0; k < std::min(ui.source_count->value, kMaxSources); k++) {
		const auto& items = ui.source[k];
		SourceParams& s = base.sources[static_cast<size_t>(k)];
		s.kind = source_kind(items.kind->value);
		if (s.kind == SourceKind::Layer && source_layer(items, object) < 0) s.kind = SourceKind::None;
		if (s.kind == SourceKind::None) continue;
		s.timing = source_timing(items.timing->value);
		const auto add = [&](const FILTER_ITEM_TRACK* item, float SourceParams::*part, double unit = 1.0) { list.push_back({ item, unit, nullptr, static_cast<size_t>(k), part }); };
		if (s.kind == SourceKind::Edge) {
			s.edge = source_edge(items.edge->value);
		} else if (s.kind != SourceKind::Layer) {
			add(items.x, &SourceParams::x);
			add(items.y, &SourceParams::y);
		}
		if (s.kind == SourceKind::Line) {
			add(items.x2, &SourceParams::x2);
			add(items.y2, &SourceParams::y2);
		}
		if (s.kind == SourceKind::Box) {
			add(items.width, &SourceParams::width);
			add(items.height, &SourceParams::height);
			add(items.angle, &SourceParams::angle);
		} else if (s.kind != SourceKind::Edge && s.kind != SourceKind::Layer) {
			add(items.size, &SourceParams::size);
		}
		add(items.smoke, &SourceParams::smoke, 100.0);
		add(items.heat, &SourceParams::heat, 100.0);
		add(items.speed, &SourceParams::speed);
		add(items.direction, &SourceParams::direction);
		add(items.radial, &SourceParams::radial);
		if (s.kind != SourceKind::Edge) add(items.inherit, &SourceParams::inherit, 100.0);
		add(items.start, &SourceParams::start);
		if (s.timing != Timing::Once) add(items.end, &SourceParams::end);
		if (s.timing == Timing::Interval) add(items.interval, &SourceParams::interval);
		if (s.timing != Timing::Always) add(items.length, &SourceParams::length);
		add(items.blur, &SourceParams::blur);
		add(items.noise, &SourceParams::noise, 100.0);
		add(items.noise_size, &SourceParams::noise_size);
	}
}

std::vector<Track> used_tracks(const ui::EffectItems& items_of, FrameParams& base, const OBJECT_INFO& object) {
	const auto& ui = items_of.common;
	using F = FrameParams;
	std::vector<Track> list = {
		{ ui.up_direction, 1.0, &F::up },		{ ui.weight, 100.0, &F::weight },		{ ui.wind, 1.0, &F::wind },
		{ ui.wind_direction, 1.0, &F::wind_direction }, { ui.viscosity, 100.0, &F::viscosity }, { ui.diffusion, 100.0, &F::diffusion }, { ui.cooling, 1.0, &F::cooling },
		{ ui.damping, 1.0, &F::damping },	  { ui.turb_size, 1.0, &F::turb_size },			{ ui.turb_change, 100.0, &F::turb_change }, { ui.turb_detail, 1.0, &F::turb_detail },
		{ ui.turb_seed, 1.0, &F::turb_seed },
	};
	base = {};
	base.sources = {};
	base.turb_inside = ui.turb_inside->value;
	if (const auto* const f = items_of.fluid) {
		list.insert(list.end(), { { f->buoyancy, 100.0, &F::buoyancy }, { f->swirl, 100.0, &F::swirl }, { f->turbulence, 100.0, &F::turbulence }, { f->fade, 1.0, &F::fade }, { f->speed, 100.0, &F::speed } });
		use_sources(*f, list, base, object);
	}
	if (const auto* const f = items_of.fluidize) {
		list.insert(list.end(), { { f->swirl, 100.0, &F::swirl }, { f->turbulence, 100.0, &F::turbulence }, { f->fade, 1.0, &F::fade }, { f->speed, 100.0, &F::speed } });
		const int kind = f->kind->value;
		if (kind == ui::kMelt || kind == ui::kFlow) list.push_back({ f->strength, 100.0, nullptr, 0, nullptr, nullptr, nullptr, kind == ui::kMelt ? &SheetParams::melt : &SheetParams::flow });
	}
	for (int k = 0; k < std::min(ui.obstacle_count->value, kMaxObstacles); k++) {
		const auto& items = ui.obstacle[k];
		ObstacleParams& o = base.obstacles[static_cast<size_t>(k)];
		const auto add = [&](const FILTER_ITEM_TRACK* item, float ObstacleParams::*side, double unit = 1.0) { list.push_back({ item, unit, nullptr, static_cast<size_t>(k), nullptr, side }); };
		if (items.kind->value == ui::kObstacleLayer) {
			if (obstacle_layer(items, object) < 0) continue;
			o.kind = ObstacleKind::Layer;
			o.invert = items.invert->value;
		} else {
			const bool box = items.kind->value == ui::kObstacleBox;
			o.kind = box ? ObstacleKind::Box : ObstacleKind::Circle;
			add(items.x, &ObstacleParams::x);
			add(items.y, &ObstacleParams::y);
			add(box ? items.width : items.size, &ObstacleParams::width);
			if (box) {
				add(items.height, &ObstacleParams::height);
				add(items.angle, &ObstacleParams::angle);
			}
		}
		add(items.slip, &ObstacleParams::slip, 100.0);
	}
	for (int k = 0; k < std::min(ui.force_count->value, kMaxForces); k++) {
		const auto& items = ui.force[k];
		const ForceKind kind = base.forces[static_cast<size_t>(k)].kind = force_kind(items.kind->value);
		if (kind == ForceKind::None) continue;
		const auto add = [&](const FILTER_ITEM_TRACK* item, float ForceParams::*pull, double unit = 1.0) { list.push_back({ item, unit, nullptr, static_cast<size_t>(k), nullptr, nullptr, pull }); };
		add(items.x, &ForceParams::x);
		add(items.y, &ForceParams::y);
		add(items.size, &ForceParams::size);
		add(items.strength, &ForceParams::strength, 100.0);
		if (kind == ForceKind::Wind) add(items.direction, &ForceParams::direction);
		add(items.blur, &ForceParams::blur, 100.0);
	}
	return list;
}

double cell_size(int choice) {
	switch (choice) {
	case ui::kSimQuarter: return 4.0;
	case ui::kSimFull: return 1.0;
	case ui::kSimDouble: return 0.5;
	default: return 2.0;
	}
}

double texel_size(int choice) { return choice == ui::kColorHalf ? 2.0 : choice == ui::kColorDouble ? 0.5 : 1.0; }

// 1つのエフェクトの項目を読む
class Reader {
public:
	explicit Reader(const FILTER_PROC_VIDEO& video)
		: edit_(*video.edit), object_(*video.object), count_(std::max(object_.frame_e - object_.frame_s + 1, 1)) {}

	int count() const { return count_; }
	// 保存される形の文字列。移動があると「0.0,500.0,直線移動,0」のように「,」が入る（docs/05 #10）
	std::string text(const FILTER_ITEM_TRACK* item) const {
		const char* s = object_.effect_handle ? edit_.get_effect_item_value(object_.effect_handle, item->name) : nullptr;
		return s ? s : "";
	}
	// 読めなかったとき（空）は、あると見なす
	static bool moves(const std::string& text) { return text.empty() || text.find(',') != std::string::npos; }
	// 始まりを0としたフレームの値。番号はシーンのフレームで渡す。始まりより前は移動の延長になるので読まない（docs/05 #4）
	bool value(const FILTER_ITEM_TRACK* item, int frame, double& out) const {
		return object_.effect_handle && edit_.get_effect_track_value(object_.effect_handle, item->name, object_.frame_s + std::clamp(frame, 0, count_ - 1), &out);
	}
	// 中間点の位置（始まりから何フレーム目か）
	std::string sections() const {
		std::string out = std::to_string(count_);
		if (!object_.handle) return out;
		for (int i = 0; i < edit_.get_object_section_num(object_.handle); i++)
			out += "|" + std::to_string(edit_.get_object_section_frame(object_.handle, i) - object_.frame_s);
		return out;
	}

private:
	const EDIT_SECTION& edit_;
	const OBJECT_INFO& object_;
	int count_;
};

SimSetup read_setup(const ui::EffectItems& items, const SCENE_INFO& scene, const Reader& reader, bool saving) {
	const auto& ui = items.common;
	SimSetup s;
	s.width = scene.width;
	s.height = scene.height;
	s.rate = scene.rate;
	s.scale = scene.scale;
	s.cell = cell_size(ui.sim_size->value);
	if (saving && ui.save_size->value == ui::kSaveFull) s.cell = cell_size(ui::kSimFull);
	if (saving && ui.save_size->value == ui::kSaveDouble) s.cell = cell_size(ui::kSimDouble);
	s.texel = texel_size(ui.color_size->value);
	s.substeps = ui.substeps->value;
	s.fine = ui.quality->value == ui::kQualityHigh;
	if (items.fluid && !reader.value(items.fluid->preroll, 0, s.preroll)) s.preroll = items.fluid->preroll->value;
	if (items.fluidize) {
		double start = 0.0;
		if (!reader.value(items.fluidize->start, 0, start)) start = items.fluidize->start->value;
		s.preroll = 0.0;
		s.begin = std::max(static_cast<int>(std::lround(start / make_stepping(s).frame_time)), 0);
	}
	s.borders = { border(ui.border_left->value), border(ui.border_top->value), border(ui.border_right->value), border(ui.border_bottom->value) };
	return s;
}

Channel channel_of(int choice) { return choice == ui::kChannelLuma ? Channel::Luma : choice == ui::kChannelColor ? Channel::Color : Channel::Alpha; }

} // namespace

std::vector<Layers::Use> History::used_layers(const FILTER_PROC_VIDEO& video, const Cloth& cloth) const {
	const auto& ui = items_.common;
	const Reader reader(video);
	std::vector<Layers::Use> uses;
	if (items_.fluidize && cloth.emits()) uses.push_back({ 0, Layers::kOwn, Channel::Color });
	for (int k = 0; items_.fluid && k < std::min(items_.fluid->source_count->value, kMaxSources); k++) {
		const auto& items = items_.fluid->source[k];
		const int layer = source_layer(items, *video.object);
		if (layer < 0) continue;
		// ぼかすなら、粗い絵で足りる（sim/pictures.cpp の Stamp と同じ割合）
		const bool steady = !Reader::moves(reader.text(items.blur));
		uses.push_back({ k, layer, channel_of(items.channel->value), steady ? std::max(items.blur->value / 8.0, 1.0) : 1.0 });
	}
	for (int k = 0; k < std::min(ui.obstacle_count->value, kMaxObstacles); k++) {
		const auto& items = ui.obstacle[k];
		const int layer = obstacle_layer(items, *video.object);
		if (layer >= 0) uses.push_back({ k, layer, channel_of(items.channel->value), 1.0, true });
	}
	return uses;
}

std::shared_ptr<const Record> History::read(const FILTER_PROC_VIDEO& video, bool saving, const Layers& layers, const Cloth& cloth) {
	const std::lock_guard lock(mutex_);
	const Reader reader(video);
	const std::vector<Layers::Use> uses = used_layers(video, cloth);
	SimSetup setup = read_setup(items_, *video.scene, reader, saving);
	if (items_.fluidize) {
		setup.width = cloth.area().width;
		setup.height = cloth.area().height;
		setup.map = !cloth.emits();
		setup.dye = cloth.emits();
	}
	setup.tint = std::any_of(uses.begin(), uses.end(), [](const Layers::Use& u) { return u.channel == Channel::Color; });
	FrameParams base;
	const std::vector<Track> tracks = used_tracks(items_, base, *video.object);
	if (setup.dye) base.sources[0] = sheet_source({});  // 置き方は、Layers::fill が入れる
	setup.solid = std::any_of(base.obstacles.begin(), base.obstacles.end(), [](const ObstacleParams& o) { return o.kind != ObstacleKind::None; });
	std::string text = reader.sections() + (base.turb_inside ? "|in" : "|all");
	if (items_.fluidize) text += "|" + std::to_string(items_.fluidize->kind->value);
	for (const auto& source : base.sources)
		text += "|" + std::to_string(static_cast<int>(source.kind)) + "," + std::to_string(static_cast<int>(source.edge)) + "," + std::to_string(static_cast<int>(source.timing));
	for (const auto& obstacle : base.obstacles) text += "|" + std::to_string(static_cast<int>(obstacle.kind)) + (obstacle.invert ? "!" : "");
	for (const auto& force : base.forces) text += "|" + std::to_string(static_cast<int>(force.kind));
	std::vector<const Track*> moving;
	for (const auto& t : tracks) {
		const std::string value = reader.text(t.item);
		text += "\n" + value;
		if (Reader::moves(value)) moving.push_back(&t);
	}
	const auto put = [&](const Track& t, int frame, FrameParams& p) {
		double v = 0.0;
		if (!reader.value(t.item, frame, v)) {
			if (!warned_) log::warn(L"「%ls」の過去の値を読めないので、今の値を使う", t.item->name);
			warned_ = true;
			v = t.item->value;
		}
		t.put(p, v);
	};
	if (record_ && record_->setup == setup && text == text_) {
		// 文字列に出ない変化（時間制御など）を見つけるため、何か所かの値も比べる
		constexpr int kSamples = 16;
		const auto same = [&](int frame) {
			FrameParams p = record_->at(frame);
			for (const Track* t : moving) put(*t, frame, p);
			settle(p, frame == 0);
			return p == record_->at(frame);
		};
		bool unchanged = same(video.object->frame);
		for (int i = 0; i < kSamples && unchanged && !moving.empty(); i++) unchanged = same((reader.count() - 1) * i / (kSamples - 1));
		if (unchanged) return add_layers(layers, uses, cloth, reader.count());
	}
	auto record = std::make_shared<Record>();
	record->setup = setup;
	record->frames.front() = base;
	for (const auto& t : tracks) put(t, 0, record->frames.front());
	if (!moving.empty() || drifts(record->frames.front())) record->frames.resize(static_cast<size_t>(reader.count()), record->frames.front());
	for (int i = 1; i < static_cast<int>(record->frames.size()); i++)
		for (const Track* t : moving) put(*t, i, record->frames[static_cast<size_t>(i)]);
	record->link_motion();
	record->shorten();
	record_ = std::move(record);
	text_ = std::move(text);
	return add_layers(layers, uses, cloth, reader.count());
}

std::shared_ptr<const Record> History::add_layers(const Layers& layers, const std::vector<Layers::Use>& uses, const Cloth& cloth, int count) {
	if (uses.empty() && !items_.fluidize) return record_;
	if (full_ && full_from_ == record_ && revision_ == layers.revision() && cloth_ == cloth.revision()) return full_;
	auto record = std::make_shared<Record>(*record_);
	record->frames.resize(static_cast<size_t>(count), record->frames.back());
	layers.fill(record->frames);
	if (items_.fluidize) cloth.fill(record->frames);
	record->link_motion();
	record->shorten();
	full_ = std::move(record);
	full_from_ = record_;
	revision_ = layers.revision();
	cloth_ = cloth.revision();
	return full_;
}

} // namespace f2d

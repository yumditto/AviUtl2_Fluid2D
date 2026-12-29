#include "history.h"

#include <algorithm>
#include <array>

#include "items.h"
#include "log.h"

namespace f2d {

namespace {

// フレームごとに読む項目と、入れる場所。unit は、画面の値のいくつが1か
struct Track {
	const FILTER_ITEM_TRACK* item;
	double unit;
	double& (*value)(FrameParams&);
};

const auto& tracks() {
	static const auto& ui = ui::fluid();
	static const auto& source = ui.source[0];
	static const std::array list = {
		Track{ ui.buoyancy, 100.0, [](FrameParams& p) -> double& { return p.buoyancy; } },
		Track{ ui.cooling, 1.0, [](FrameParams& p) -> double& { return p.cooling; } },
		Track{ ui.fade, 1.0, [](FrameParams& p) -> double& { return p.fade; } },
		Track{ source.x, 1.0, [](FrameParams& p) -> double& { return p.source.x; } },
		Track{ source.y, 1.0, [](FrameParams& p) -> double& { return p.source.y; } },
		Track{ source.size, 1.0, [](FrameParams& p) -> double& { return p.source.size; } },
		Track{ source.blur, 1.0, [](FrameParams& p) -> double& { return p.source.blur; } },
		Track{ source.heat, 100.0, [](FrameParams& p) -> double& { return p.source.heat; } },
		Track{ source.smoke, 100.0, [](FrameParams& p) -> double& { return p.source.smoke; } },
	};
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

SimSetup read_setup(const SCENE_INFO& scene, const Reader& reader, bool saving) {
	const auto& ui = ui::fluid();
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
	if (!reader.value(ui.preroll, 0, s.preroll)) s.preroll = ui.preroll->value;
	return s;
}

} // namespace

std::shared_ptr<const Record> History::read(const FILTER_PROC_VIDEO& video, bool saving) {
	const std::lock_guard lock(mutex_);
	const Reader reader(video);
	const SimSetup setup = read_setup(*video.scene, reader, saving);
	std::string text = reader.sections();
	std::vector<const Track*> moving;
	for (const auto& t : tracks()) {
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
		t.value(p) = v / t.unit;
	};
	if (record_ && record_->setup == setup && text == text_) {
		// 文字列に出ない変化（時間制御など）を見つけるため、何か所かの値も比べる
		constexpr int kSamples = 16;
		const auto same = [&](int frame) {
			FrameParams p = record_->at(frame);
			for (const Track* t : moving) put(*t, frame, p);
			return p == record_->at(frame);
		};
		bool unchanged = same(video.object->frame);
		for (int i = 0; i < kSamples && unchanged && !moving.empty(); i++) unchanged = same((reader.count() - 1) * i / (kSamples - 1));
		if (unchanged) return record_;
	}
	auto record = std::make_shared<Record>();
	record->setup = setup;
	for (const auto& t : tracks()) put(t, 0, record->frames.front());
	if (!moving.empty()) {
		record->frames.resize(static_cast<size_t>(reader.count()), record->frames.front());
		for (int i = 1; i < reader.count(); i++)
			for (const Track* t : moving) put(*t, i, record->frames[static_cast<size_t>(i)]);
		record->shorten();
	}
	record_ = std::move(record);
	text_ = std::move(text);
	return record_;
}

} // namespace f2d

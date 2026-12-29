// 「流体」。設定から流れを計算し、画面と同じ大きさの絵にして出す
#include <d3d11.h>

#include <algorithm>
#include <exception>
#include <map>
#include <memory>
#include <string>

#include "effects.h"
#include "f2d_version.h"
#include "history.h"
#include "host.h"
#include "items.h"
#include "log.h"
#include "sim/look.h"
#include "sim/simulation.h"

namespace f2d {

namespace {

// 計算の時間を集めて、ときどきログに出す
class TimeLog {
public:
	void add(double ms, const SimSetup& setup, const Grid& grid) {
		if (setup.width != width_ || setup.height != height_ || grid != grid_) {
			*this = TimeLog{};
			width_ = setup.width;
			height_ = setup.height;
			grid_ = grid;
		}
		sum_ += ms;
		most_ = std::max(most_, ms);
		if (++count_ < next_) return;
		const Stepping s = make_stepping(setup);
		log::info(L"計算の時間：1フレーム 平均 %.2f ms、最大 %.2f ms（%d フレーム、画面 %dx%d、升目 %dx%d、分割 %d）", sum_ / count_, most_, count_, width_, height_,
				  grid_.nx, grid_.ny, s.substeps);
		sum_ = most_ = 0.0;
		count_ = 0;
		next_ = kLater;
	}

private:
	static constexpr int kFirst = 120, kLater = 1200;  // 最初は早めに、あとはたまに
	int width_ = 0, height_ = 0;
	Grid grid_;
	double sum_ = 0.0, most_ = 0.0;
	int count_ = 0, next_ = kFirst;
};

struct Instance {
	History history;
	sim::Simulation simulation;
	sim::Look look;
	TimeLog times;
	bool failed = false;  // 同じ失敗を毎フレームログに出さない
};

// 今ある「流体」。エフェクトのID → データ。gpu().mutex を持って使う
auto& instances() {
	static auto* list = new std::map<int64_t, Instance*>();	 // func_destroy より先に消えないように、消さない
	return *list;
}

void clear(Instance& inst) {
	const auto usage = inst.simulation.usage();
	const auto& same = inst.simulation.fingerprint().report();
	const double mb = static_cast<double>(usage.state_bytes) / 1e6;
	inst.simulation.clear();
	std::wstring different = std::to_wstring(same.different);
	if (same.different) different += L"（最初は " + std::to_wstring(same.first) + L" フレーム目）";
	log::info(L"キャッシュを消した：VRAM %d フレーム分 %.0f MB、メモリ %d フレーム分 %.0f MB。計算した数 %lld、そのうち前の結果と比べた数 %lld、違った数 %ls", static_cast<int>(usage.vram_count),
			  static_cast<double>(usage.vram_count) * mb, static_cast<int>(usage.memory_count), static_cast<double>(usage.memory_count) * mb, inst.simulation.computed(),
			  same.compared, different.c_str());
}

sim::CacheLimits read_limits() {
	const auto& ui = ui::fluid();
	sim::CacheLimits limits;
	limits.interval = static_cast<int>(ui.checkpoint->value);
	limits.vram = ui.vram_limit->value * 1e9;
	limits.memory = ui.memory_limit->value * 1e9;
	return limits;
}

LookParams read_look() {
	const auto& ui = ui::fluid();
	const PIXEL_RGBA c = ui.source[0].color->value.get_color();
	LookParams p;
	p.color[0] = c.r / 255.0f;
	p.color[1] = c.g / 255.0f;
	p.color[2] = c.b / 255.0f;
	p.density = ui.density->value / 100.0;
	return p;
}

// まだ作っていない表示では、「結果」を出す
sim::View read_view() {
	switch (ui::fluid().view->value) {
	case ui::kViewVelocity: return sim::View::Velocity;
	case ui::kViewPressure: return sim::View::Pressure;
	case ui::kViewHeat: return sim::View::Heat;
	default: return sim::View::Result;
	}
}

bool paint(ID3D11Texture2D* target, Instance& inst, const std::shared_ptr<const Record>& record, int frame, std::wstring& error) {
	if (!target) {
		error = L"オブジェクトの画像がない";
		return false;
	}
	sim::ComPtr<ID3D11Device> d3d;
	target->GetDevice(&d3d);
	const std::lock_guard lock(gpu().mutex);
	auto& device = gpu().device;
	if (!device.attach(d3d.Get(), error)) return false;
	const sim::StateScope scope(device);
	if (!inst.simulation.advance(device, record, frame, read_limits(), error)) return false;
	for (const double ms : inst.simulation.take_times()) inst.times.add(ms, record->setup, inst.simulation.solver().grid());
	return inst.look.draw(device, inst.simulation.solver(), inst.simulation.state(), read_view(), read_look(), target, error);
}

bool draw(FILTER_PROC_VIDEO* video) {
	auto* inst = static_cast<Instance*>(video->userdata);
	const int w = video->scene->width, h = video->scene->height;
	if (!inst || w <= 0 || h <= 0) return false;
	video->set_image_data(nullptr, w, h);
	std::wstring error;
	const bool ok = paint(video->get_image_texture2d(), *inst, inst->history.read(*video), video->object->frame, error);
	if (!ok) {
		if (!inst->failed) log::error(L"流体を描けない：%ls", error.c_str());
		video->clear_image_resource(L"object", PIXEL_RGBA(0, 0, 0, 0));
	}
	inst->failed = !ok;
	return true;
}

// 例外は本体に返さない
bool func_proc_video(FILTER_PROC_VIDEO* video) {
	try {
		return draw(video);
	} catch (const std::exception& e) {
		log::error(L"流体の描画を止めた：%hs", e.what());
		return false;
	}
}

void* func_create(int64_t effect_id) {
	auto* inst = new Instance();
	const std::lock_guard lock(gpu().mutex);
	instances()[effect_id] = inst;
	return inst;
}

void func_destroy(int64_t effect_id, void* userdata) {
	const std::lock_guard lock(gpu().mutex);  // GPUの物を描画の途中で放さない
	instances().erase(effect_id);
	delete static_cast<Instance*>(userdata);
}

FILTER_PLUGIN_TABLE g_table = {
	FILTER_PLUGIN_TABLE::FLAG_VIDEO | FILTER_PLUGIN_TABLE::FLAG_INPUT | FILTER_PLUGIN_TABLE::FLAG_USERDATA,
	L"流体",  // 保存される名前。公開名が変わっても変えない（docs/04）
	nullptr,
	L"流体（" F2D_PRODUCT_TITLE L"） version " F2D_VERSION_STRING L" By yumditto",
	nullptr,  // 設定項目（fluid_table で入れる）
	func_proc_video,
	nullptr,
	func_create,
	func_destroy,
};

} // namespace

FILTER_PLUGIN_TABLE* fluid_table() {
	g_table.items = ui::fluid_set().list;
	return &g_table;
}

bool clear_fluid(int64_t effect_id) {
	const std::lock_guard lock(gpu().mutex);
	const auto i = instances().find(effect_id);
	if (i == instances().end()) return false;
	clear(*i->second);
	return true;
}

void clear_all_fluids() {
	const std::lock_guard lock(gpu().mutex);
	for (const auto& [id, inst] : instances()) clear(*inst);
}

} // namespace f2d

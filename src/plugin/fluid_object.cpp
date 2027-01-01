// 「流体」。設定から流れを計算し、画面と同じ大きさの絵にして出す
#include <d3d11.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <exception>
#include <iterator>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "anchors.h"
#include "effects.h"
#include "f2d_version.h"
#include "history.h"
#include "host.h"
#include "items.h"
#include "layers.h"
#include "log.h"
#include "overlay.h"
#include "precompute.h"
#include "redraw.h"
#include "sim/look.h"
#include "sim/pool.h"

namespace f2d {

namespace {

// 計算の時間を集めて、ときどきログに出す
class TimeLog {
public:
	void add(double ms, const SimSetup& setup, const Grid& grid) {
		if (setup.width != width_ || setup.height != height_ || grid != grid_) {
			const bool same_size = setup.width == width_ && setup.height == height_ && grid.nx == grid_.nx && grid.ny == grid_.ny && grid.smoke_x == grid_.smoke_x;
			const auto totals = totals_;
			*this = TimeLog{};
			if (same_size) totals_ = totals;
			width_ = setup.width;
			height_ = setup.height;
			grid_ = grid;
		}
		sum_ += ms;
		most_ = std::max(most_, ms);
		Total& total = totals_[(grid.fine ? 2 : 0) + (grid.solid ? 1 : 0)];
		total.sum += ms;
		total.most = std::max(total.most, ms);
		total.count++;
		if (++count_ < next_) return;
		const Stepping s = make_stepping(setup);
		log::info(L"計算の時間：1フレーム 平均 %.2f ms、最大 %.2f ms（%d フレーム、画面 %dx%d、升目 %dx%d、分割 %d）", sum_ / count_, most_, count_, width_, height_,
				  grid_.nx, grid_.ny, s.substeps);
		sum_ = most_ = 0.0;
		count_ = 0;
		next_ = kLater;
	}
	// 今の画面の大きさで計算した、全部のフレームの時間。重さが違うので、計算の質と、障害物があるかで分ける。まだなければ空
	std::wstring total() const {
		static constexpr std::array<const wchar_t*, 4> kNames = { L"標準", L"標準・障害物あり", L"高品質", L"高品質・障害物あり" };
		std::wstring all;
		for (size_t i = 0; i < totals_.size(); i++) {
			const Total& t = totals_[i];
			if (!t.count) continue;
			wchar_t text[96];
			std::swprintf(text, std::size(text), L"平均 %.2f ms、最大 %.2f ms（%ls）", t.sum / t.count, t.most, kNames[i]);
			all += (all.empty() ? L"。計算の時間は" : L"、") + std::wstring(text);
		}
		return all;
	}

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

struct Instance {
	Layers layers;
	History history;
	sim::Fluid preview{ gpu().pool };
	std::unique_ptr<sim::Fluid> saving;	 // 書き出しの品質が違うときだけ使う。プレビューの状態を残しておくため
	sim::Look look;
	TimeLog times;
	bool failed = false, lacked = false;  // 同じことを毎フレームログに出さない
	bool drawing = false;
	int reported = 0;  // ログに出した、計算し直して違った所の数
	std::vector<std::wstring> origins;	// そのうち、始めの何個かの短い説明
};

// 今ある「流体」。エフェクトのID → データ。gpu().mutex を持って使う
auto& instances() {
	static auto* list = new std::map<int64_t, Instance*>();	 // func_destroy より先に消えないように、消さない
	return *list;
}

void clear(Instance& inst) {
	auto& simulation = inst.preview.simulation;
	const auto& same = simulation.fingerprint().report();
	const size_t vram = simulation.cached().vram().size(), memory = simulation.cached().memory().size();
	const double mb = simulation.state_bytes() / 1e6;
	simulation.clear();
	inst.saving.reset();
	std::wstring different = std::to_wstring(same.different);
	if (same.different) {
		wchar_t most[64];
		std::swprintf(most, std::size(most), L"、いちばん大きい違い %.3g", same.most);
		different += L"（最初は " + std::to_wstring(same.first) + L" フレーム目" + most + L"）";
		for (const auto& origin : inst.origins) different += L" " + origin;
	}
	// 別のレイヤーの過去の絵は、消すとまた描かれるまで作れないので残す
	const auto& pictures = inst.layers.pictures;
	const std::wstring kept = pictures.count() ? L"。別のレイヤーの絵 " + std::to_wstring(pictures.count()) + L" 枚 " + std::to_wstring(std::lround(pictures.bytes() / 1e6)) + L" MB は残した" : L"";
	log::info(L"キャッシュを消した：VRAM %d フレーム分 %.0f MB、メモリ %d フレーム分 %.0f MB。計算した数 %lld、そのうち前の結果と比べた数 %lld、違った数 %ls%ls%ls", static_cast<int>(vram),
			  static_cast<double>(vram) * mb, static_cast<int>(memory), static_cast<double>(memory) * mb, simulation.computed(), same.compared, different.c_str(), inst.times.total().c_str(), kept.c_str());
}

// 計算し直した結果が前と違ったとき、どこの何が違ったかをログに出す（docs/05 #32）。「キャッシュを消す」の行にも、始めの何個かを短く入れる
void report_differences(Instance& inst) {
	using F = sim::Fingerprint;
	for (const auto& d : inst.preview.simulation.fingerprint().take_differences()) {
		constexpr int kMost = 20;
		constexpr size_t kShort = 4;
		wchar_t again[128] = L"やり直していない";
		if (d.texels == 0) std::swprintf(again, std::size(again), L"やり直しても今と同じ");
		else if (d.texels > 0) std::swprintf(again, std::size(again), L"やり直すと %d 画素違う（%.6g と %.6g）", *d.texels, d.now_value, d.again_value);
		if (inst.origins.size() < kShort) {
			wchar_t text[256];
			std::swprintf(text, std::size(text), L"[%d：%lld→%lld 番目、流速%d 熱%d 煙%d 値%d 升目%d 絵%d/%d、差 %.3g、%ls]", d.frame, d.before, d.now, d.places[F::kVelocity], d.places[F::kHeat], d.places[F::kSmoke], d.values ? 1 : 0,
						  d.places[F::kOpen], d.places[F::kShapes], d.places[F::kPictures], d.amount, again);
			inst.origins.push_back(text);
		}
		if (inst.reported++ >= kMost) continue;
		log::warn(L"計算し直した結果が、前と違った：%d フレーム目（%lld 番目と %lld 番目の計算）。違う場所は、流速 %d・熱 %d・煙 %d（画面を64に分けた数。左から %d、上から %d）。煙の量の差は %.3g。使った物は、値が%ls、障害物の升目 %d・障害物の絵 %d・発生源の絵 %d。%ls",
				  d.frame, d.before, d.now, d.places[F::kVelocity], d.places[F::kHeat], d.places[F::kSmoke], d.x + 1, d.y + 1, d.amount, d.values ? L"違う" : L"同じ", d.places[F::kOpen], d.places[F::kShapes], d.places[F::kPictures],
				  again);
	}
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
	LookParams p;
	for (size_t k = 0; k < p.colors.size(); k++) {
		const PIXEL_RGBA c = ui.source[k].color->value.get_color();
		p.colors[k] = { c.r / 255.0f, c.g / 255.0f, c.b / 255.0f };
	}
	p.density = ui.density->value / 100.0;
	return p;
}

// 「キャッシュの状態」では、「結果」の上に重ねて描く
sim::View read_view() {
	switch (ui::fluid().view->value) {
	case ui::kViewVelocity: return sim::View::Velocity;
	case ui::kViewPressure: return sim::View::Pressure;
	case ui::kViewHeat: return sim::View::Heat;
	case ui::kViewObstacle: return sim::View::Obstacle;
	case ui::kViewSource: return sim::View::Source;
	default: return sim::View::Result;
	}
}

// 「キャッシュの状態」の中身
overlay::Cache read_cache(const sim::Simulation& simulation, int frames, int now) {
	overlay::Cache c;
	c.now = now;
	c.held.resize(static_cast<size_t>(std::max(frames, 1)));
	const auto mark = [&](const auto& states, overlay::Held held) {
		for (const auto& [frame, state] : states)
			if (frame >= 0 && frame < frames) c.held[static_cast<size_t>(frame)] = held;
	};
	const auto& cached = simulation.cached();
	mark(cached.memory(), overlay::Held::Memory);
	mark(cached.vram(), overlay::Held::Vram);
	const auto part = [&](size_t count) { return std::to_wstring(count) + L"フレーム " + std::to_wstring(std::lround(static_cast<double>(count) * simulation.state_bytes() / 1e6)) + L" MB"; };
	const auto& same = simulation.fingerprint().report();
	c.vram = L"VRAM " + part(cached.vram().size());
	c.memory = L"メモリ " + part(cached.memory().size()) + L"（" + std::to_wstring(cached.interval()) + L"フレームごと）";
	c.compared = L"計算し直して比べた数 " + std::to_wstring(same.compared) + L"、違った数 " + std::to_wstring(same.different);
	return c;
}

// 頼まれたフレームまで計算する。別のレイヤーの絵がなければ、鍵を放して作り直してから続ける。どうしても作れなければ、lacks を true にして止まる
bool compute(FILTER_PROC_VIDEO& video, Instance& inst, sim::Fluid& fluid, sim::Pool::Request& request, bool saving, bool& lacks, std::wstring& error) {
	for (bool first = true;; first = false) {
		const auto begin = std::chrono::steady_clock::now();
		if (!first) {
			lacks = !inst.layers.prepare(video, *request.record, *fluid.simulation.lacks(), request.frame);
			if (lacks) return true;
			request.record = inst.history.read(video, saving, inst.layers);
		}
		const double used = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
		const std::lock_guard lock(gpu().mutex);
		auto& device = gpu().device;
		const sim::StateScope scope(device);
		if (!(first ? gpu().pool.advance(device, fluid, request, error) : gpu().pool.resume(device, fluid, request, used, error))) return false;
		if (!fluid.simulation.lacks() || (!first && !gpu().pool.can_wait(fluid))) return true;
	}
}

bool paint(FILTER_PROC_VIDEO& video, Instance& inst, bool saving, std::wstring& error) {
	const auto& ui = ui::fluid();
	const OBJECT_INFO& object = *video.object;
	const int count = std::max(object.frame_e - object.frame_s + 1, 1);
	sim::CacheLimits limits = read_limits();
	const bool separate = saving && ui.save_size->value != ui::kSaveSame;
	{
		ID3D11Texture2D* const target = video.get_image_texture2d();
		if (!target) {
			error = L"オブジェクトの画像がない";
			return false;
		}
		sim::ComPtr<ID3D11Device> d3d;
		target->GetDevice(&d3d);
		const std::lock_guard lock(gpu().mutex);
		if (!gpu().device.attach(d3d.Get(), error)) return false;
		if (!separate) inst.saving.reset();
		else if (!inst.saving) inst.saving = std::make_unique<sim::Fluid>(gpu().pool);
		inst.layers.pictures.set_limit(limits.memory * 0.5);  // 「メモリの上限」を、流れの状態と分け合う
	}
	// 本体の関数は、鍵を持たないで呼ぶ
	inst.layers.read(video, used_layers(video), saving);
	limits.memory = std::max(limits.memory - inst.layers.pictures.bytes(), 0.0);
	sim::Fluid& fluid = separate ? *inst.saving : inst.preview;
	const precompute::Status job = saving ? precompute::Status{} : precompute::status(object.effect_id, object.frame);
	sim::Pool::Request request{ inst.history.read(video, saving, inst.layers), object.frame, limits, ui.wait->value, video.scene->rendering_id, &inst.layers.pictures };
	// 書き出しと事前計算では、必ず最後まで計算する。事前計算の間のほかの描画では、計算の済んだ所を出す
	if (saving || job.asked) request.seconds = sim::Simulation::kNoLimit;
	else if (job.running) request.frame = std::clamp(job.done - 1, 0, count - 1);
	bool lacks = false;
	if (!compute(video, inst, fluid, request, saving, lacks, error)) return false;

	ID3D11Texture2D* const target = video.get_image_texture2d();  // 本体の関数を呼んだので、受け取り直す
	const std::lock_guard lock(gpu().mutex);
	auto& device = gpu().device;
	const sim::StateScope scope(device);
	auto& simulation = fluid.simulation;
	for (const double ms : simulation.take_times()) inst.times.add(ms, request.record->setup, simulation.solver().grid());
	report_differences(inst);
	if (!inst.look.draw(device, simulation.solver(), simulation.state(), read_view(), read_look(), target, error)) return false;
	if (ui.view->value == ui::kViewCache) overlay::draw_cache(device, target, read_cache(simulation, count, object.frame));
	if (job.running && !job.asked) {
		overlay::draw_progress(device, target, L"事前計算中", job.done, job.total);
	} else if (lacks) {
		overlay::draw_warning(device, target, L"過去の絵が足りません（「事前計算」を押してください）");
		if (!inst.lacked) log::warn(L"別のレイヤーの、過去の絵が足りません（%d フレーム目）。「品質」の「事前計算」を押してください", std::max(*simulation.lacks(), 0));
	} else if (!simulation.done()) {
		const auto [done, total] = simulation.progress();
		overlay::draw_progress(device, target, L"計算中", done, total);
		redraw::ask();
	}
	inst.lacked = lacks;
	return true;
}

bool draw(FILTER_PROC_VIDEO* video) {
	auto* inst = static_cast<Instance*>(video->userdata);
	const int w = video->scene->width, h = video->scene->height;
	if (!inst || w <= 0 || h <= 0) return false;
	video->set_image_data(nullptr, w, h);
	if (inst->drawing) return true;	 // 2つの「流体」が、お互いを発生源にしている。ここでは何も出さない
	struct Mark {
		bool& on;
		explicit Mark(bool& flag) : on(flag) { on = true; }
		~Mark() { on = false; }
	} const mark(inst->drawing);
	std::wstring error;
	const bool ok = paint(*video, *inst, host().saving(), error);
	if (!ok) {
		if (!inst->failed) log::error(L"流体を描けない：%ls", error.c_str());
		video->clear_image_resource(L"object", PIXEL_RGBA(0, 0, 0, 0));
	}
	inst->failed = !ok;
	anchors::place(*video);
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
	const std::lock_guard lock(gpu().mutex);
	auto* inst = new Instance();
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

bool is_fluid(int64_t effect_id) {
	const std::lock_guard lock(gpu().mutex);
	return instances().count(effect_id) != 0;
}

void clear_all_fluids() {
	const std::lock_guard lock(gpu().mutex);
	for (const auto& [id, inst] : instances()) clear(*inst);
}

} // namespace f2d

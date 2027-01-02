#include "instance.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <iterator>
#include <mutex>

#include "effects.h"
#include "host.h"
#include "log.h"
#include "overlay.h"
#include "redraw.h"

namespace f2d {

namespace {

// 今ある全部のエフェクト。エフェクトのID → データ。gpu().mutex を持って使う
auto& effects() {
	static auto* list = new std::map<int64_t, Effect*>();  // func_destroy より先に消えないように、消さない
	return *list;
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

constexpr size_t kOrigins = 4;  // 「キャッシュを消す」のログに入れる、計算し直して違った所の説明の数

} // namespace

//----------------------------------------------------------------------

void TimeLog::add(double ms, const SimSetup& setup, const Grid& grid, bool quiet) {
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
	total.add(ms);
	if (++count_ < next_ || quiet) return;
	const Stepping s = make_stepping(setup);
	log::info(L"計算の時間：1フレーム 平均 %.2f ms、最大 %.2f ms（%d フレーム、画面 %dx%d、升目 %dx%d、分割 %d）", sum_ / count_, most_, count_, width_, height_,
			  grid_.nx, grid_.ny, s.substeps);
	sum_ = most_ = 0.0;
	count_ = 0;
	next_ = kLater;
}

namespace {

// 「キャッシュを消す」のログに出す、計算と、絵を描く時間。まだなければ空
std::wstring text_of(const TimeLog::Totals& totals, const TimeLog::Total& drawing) {
	static constexpr std::array<const wchar_t*, 4> kNames = { L"標準", L"標準・障害物あり", L"高品質", L"高品質・障害物あり" };
	std::wstring all;
	for (size_t i = 0; i < totals.size(); i++) {
		const TimeLog::Total& t = totals[i];
		if (!t.count) continue;
		wchar_t text[96];
		std::swprintf(text, std::size(text), L"平均 %.2f ms、最大 %.2f ms（%ls）", t.sum / t.count, t.most, kNames[i]);
		all += (all.empty() ? L"。計算の時間は" : L"、") + std::wstring(text);
	}
	if (drawing.count) {
		wchar_t text[96];
		std::swprintf(text, std::size(text), L"。描く時間は平均 %.2f ms、最大 %.2f ms", drawing.sum / drawing.count, drawing.most);
		all += text;
	}
	return all;
}

} // namespace

//----------------------------------------------------------------------

Instance::Instance(const ui::EffectItems& which) : items(which), history(which), preview(gpu().pool) {}

void Instance::clear(Cleared& sum) {
	auto& simulation = preview.simulation;
	const auto& same = simulation.fingerprint().report();
	const size_t vram = simulation.cached().vram().size(), memory = simulation.cached().memory().size();
	sum.vram += vram;
	sum.memory += memory;
	sum.vram_bytes += simulation.state_bytes() * static_cast<double>(vram);
	sum.memory_bytes += simulation.state_bytes() * static_cast<double>(memory);
	simulation.clear();
	saving.reset();
	sum.computed += simulation.computed();
	sum.compared += same.compared;
	if (same.different && !sum.different) sum.first = same.first;
	sum.different += same.different;
	sum.most = std::max(sum.most, same.most);
	sum.origins.insert(sum.origins.end(), origins.begin(), origins.end());
	for (size_t i = 0; i < sum.times.size(); i++) sum.times[i] += times.totals()[i];
	sum.draw_times += draw_times;
	// 過去の絵は、消すとまた描かれるまで作れないので残す
	sum.pictures += layers.pictures.count();
	sum.picture_bytes += layers.pictures.bytes();
}

// 計算し直した結果が前と違ったとき、どこの何が違ったかをログに出す（docs/05 #32）。「キャッシュを消す」の行にも、始めの何個かを短く入れる
void Instance::report_differences() {
	using F = sim::Fingerprint;
	for (const auto& d : preview.simulation.fingerprint().take_differences()) {
		constexpr int kMost = 20;
		wchar_t again[128] = L"やり直していない";
		if (d.texels == 0) std::swprintf(again, std::size(again), L"やり直しても今と同じ");
		else if (d.texels > 0) std::swprintf(again, std::size(again), L"やり直すと %d 画素違う（%.6g と %.6g）", *d.texels, d.now_value, d.again_value);
		if (origins.size() < kOrigins) {
			wchar_t text[256];
			std::swprintf(text, std::size(text), L"[%d：%lld→%lld 番目、流速%d 熱%d 煙%d 値%d 升目%d 絵%d/%d、差 %.3g、%ls]", d.frame, d.before, d.now, d.places[F::kVelocity], d.places[F::kHeat], d.places[F::kSmoke], d.values ? 1 : 0,
						  d.places[F::kOpen], d.places[F::kShapes], d.places[F::kPictures], d.amount, again);
			origins.push_back(text);
		}
		if (reported++ >= kMost) continue;
		log::warn(L"計算し直した結果が、前と違った：%d フレーム目（%lld 番目と %lld 番目の計算）。違う場所は、流速 %d・熱 %d・煙 %d（画面を64に分けた数。左から %d、上から %d）。煙の量の差は %.3g。使った物は、値が%ls、障害物の升目 %d・障害物の絵 %d・発生源の絵 %d。%ls",
				  d.frame, d.before, d.now, d.places[F::kVelocity], d.places[F::kHeat], d.places[F::kSmoke], d.x + 1, d.y + 1, d.amount, d.values ? L"違う" : L"同じ", d.places[F::kOpen], d.places[F::kShapes], d.places[F::kPictures],
				  again);
	}
}

// 頼まれたフレームまで計算する。別のレイヤーの絵がなければ、鍵を放して作り直してから続ける。どうしても作れなければ、lacks を true にして止まる
bool Instance::compute(FILTER_PROC_VIDEO& video, sim::Fluid& fluid, sim::Pool::Request& request, bool saving, bool& lacks, std::wstring& error) {
	for (bool first = true;; first = false) {
		const auto begin = std::chrono::steady_clock::now();
		if (!first) {
			lacks = !layers.prepare(video, *request.record, *fluid.simulation.lacks(), request.frame);
			if (lacks) return true;
			request.record = history.read(video, saving, layers, cloth);
		}
		const double used = std::chrono::duration<double>(std::chrono::steady_clock::now() - begin).count();
		const std::lock_guard lock(gpu().mutex);
		auto& device = gpu().device;
		const sim::StateScope scope(device);
		if (!(first ? gpu().pool.advance(device, fluid, request, error) : gpu().pool.resume(device, fluid, request, used, error))) return false;
		if (!fluid.simulation.lacks() || (!first && !gpu().pool.can_wait(fluid))) return true;
	}
}

bool Instance::calculate(FILTER_PROC_VIDEO& video, bool is_saving, ID3D11Device* d3d, bool little, Work& out, std::wstring& error) {
	const auto& ui = items.common;
	const OBJECT_INFO& object = *video.object;
	out.now = object.frame;
	out.count = std::max(object.frame_e - object.frame_s + 1, 1);
	sim::CacheLimits limits;
	limits.interval = static_cast<int>(ui.checkpoint->value);
	limits.vram = ui.vram_limit->value * 1e9 / together;
	limits.memory = ui.memory_limit->value * 1e9 / together;
	const bool separate = is_saving && ui.save_size->value != ui::kSaveSame;
	{
		const std::lock_guard lock(gpu().mutex);
		if (!gpu().device.attach(d3d, error)) return false;
		if (!separate) saving.reset();
		else if (!saving) saving = std::make_unique<sim::Fluid>(gpu().pool);
		layers.pictures.set_limit(limits.memory * 0.5);	 // 「メモリの上限」を、流れの状態と分け合う
	}
	// 本体の関数は、鍵を持たないで呼ぶ
	layers.read(video, history.used_layers(video, cloth), is_saving, cloth.own());
	limits.memory = std::max(limits.memory - layers.pictures.bytes(), 0.0);
	out.fluid = separate ? saving.get() : &preview;
	out.job = is_saving ? precompute::Status{} : precompute::status(object.effect_id, object.frame);
	sim::Pool::Request request{ history.read(video, is_saving, layers, cloth), object.frame, limits, little ? 0.0 : ui.wait->value, video.scene->rendering_id, &layers.pictures };
	// 書き出しと事前計算では、必ず最後まで計算する。事前計算の間のほかの描画では、計算の済んだ所を出す
	if ((is_saving && !little) || out.job.asked) request.seconds = sim::Simulation::kNoLimit;
	else if (out.job.running) request.frame = std::clamp(out.job.done - 1, 0, out.count - 1);
	if (!compute(video, *out.fluid, request, is_saving, out.lacks, error)) return false;
	out.record = request.record;
	return true;
}

bool Instance::show(const Work& work, ID3D11Texture2D* target, const Draw& draw, std::wstring& error) {
	const std::lock_guard lock(gpu().mutex);
	auto& device = gpu().device;
	const sim::StateScope scope(device);
	auto& simulation = work.fluid->simulation;
	for (const double ms : simulation.take_times()) times.add(ms, work.record->setup, simulation.solver().grid(), index != 0);
	report_differences();
	if (!target) return true;
	if (draw_generation != device.generation()) draw_clock = {};
	draw_generation = device.generation();
	draw_clock.begin(device);
	const bool drawn = draw(simulation, target, error);
	draw_clock.end(device);
	for (double ms = 0.0; draw_clock.take(device, ms);) draw_times.add(ms);
	if (!drawn) return false;
	if (items.view->value == ui::kViewCache) overlay::draw_cache(device, target, read_cache(simulation, work.count, work.now));
	if (work.job.running && !work.job.asked) {
		overlay::draw_progress(device, target, L"事前計算中", work.job.done, work.job.total);
	} else if (work.lacks) {
		overlay::draw_warning(device, target, L"過去の絵が足りません（「事前計算」を押してください）");
		if (!lacked && index == 0) log::warn(L"過去の絵が足りません（%d フレーム目）。「品質」の「事前計算」を押してください", std::max(*simulation.lacks(), 0));
	} else if (!simulation.done()) {
		const auto [done, total] = simulation.progress();
		overlay::draw_progress(device, target, L"計算中", done, total);
		redraw::ask();
	}
	lacked = work.lacks;
	return true;
}

//----------------------------------------------------------------------

Effect::Effect(int64_t id, const ui::EffectItems& items) : id_(id), items_(items) {
	const std::lock_guard lock(gpu().mutex);
	effects()[id] = this;
}

Effect::~Effect() {
	const std::lock_guard lock(gpu().mutex);  // GPUの物を描画の途中で放さない
	effects().erase(id_);
	all_.clear();
}

Instance& Effect::of(const OBJECT_INFO& object) {
	const std::lock_guard lock(gpu().mutex);
	One& one = all_[{ object.id, object.index }];
	if (!one.instance) one.instance = std::make_unique<Instance>(items_);
	one.drawn = ++draws_;
	// 長く描かれていない物は捨てる（掛かっていた物が、消えたか、外れた）
	const long long kLong = 2000 + 20 * static_cast<long long>(all_.size());
	std::erase_if(all_, [&](const auto& o) { return !o.second.instance->drawing && o.second.drawn + kLong < draws_; });
	one.instance->index = object.index;
	one.instance->together = static_cast<int>(all_.size());
	return *one.instance;
}

bool Effect::clear() {
	if (all_.empty()) return false;
	Instance::Cleared sum;
	for (const auto& [id, one] : all_) one.instance->clear(sum);
	std::wstring different = std::to_wstring(sum.different);
	if (sum.different) {
		wchar_t most[64];
		std::swprintf(most, std::size(most), L"、いちばん大きい違い %.3g", sum.most);
		different += L"（最初は " + std::to_wstring(sum.first) + L" フレーム目" + most + L"）";
		for (size_t i = 0; i < std::min(sum.origins.size(), kOrigins); i++) different += L" " + sum.origins[i];
	}
	const std::wstring together = all_.size() > 1 ? L"、" + std::to_wstring(all_.size()) + L"個の合計" : L"";
	const std::wstring kept = sum.pictures ? L"。過去の絵 " + std::to_wstring(sum.pictures) + L" 枚 " + std::to_wstring(std::lround(sum.picture_bytes / 1e6)) + L" MB は残した" : L"";
	log::info(L"キャッシュを消した（%ls%ls）：VRAM %d フレーム分 %.0f MB、メモリ %d フレーム分 %.0f MB。計算した数 %lld、そのうち前の結果と比べた数 %lld、違った数 %ls%ls%ls", items_.name, together.c_str(), static_cast<int>(sum.vram),
			  sum.vram_bytes / 1e6, static_cast<int>(sum.memory), sum.memory_bytes / 1e6, sum.computed, sum.compared, different.c_str(), text_of(sum.times, sum.draw_times).c_str(), kept.c_str());
	return true;
}

bool clear_effect(int64_t effect_id) {
	const std::lock_guard lock(gpu().mutex);
	const auto i = effects().find(effect_id);
	return i != effects().end() && i->second->clear();
}

bool has_effect(int64_t effect_id) {
	const std::lock_guard lock(gpu().mutex);
	return effects().count(effect_id) != 0;
}

void clear_all_effects() {
	const std::lock_guard lock(gpu().mutex);
	for (const auto& [id, effect] : effects()) effect->clear();
}

} // namespace f2d

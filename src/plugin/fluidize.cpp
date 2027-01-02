// 「流体化」。掛けた絵の曲がり方を計算し、今のフレームの絵を曲げて、画面と同じ大きさの絵にして出す
#include <d3d11.h>

#include <algorithm>
#include <exception>
#include <string>

#include "anchors.h"
#include "core/motion.h"
#include "core/stepping.h"
#include "effects.h"
#include "f2d_version.h"
#include "host.h"
#include "instance.h"
#include "log.h"

namespace f2d {

namespace {

enum class Showing { Result, FlowMap, Other };
Showing read_view(sim::View& view) {
	switch (ui::fluidize().view->value) {
	case ui::kViewVelocity: view = sim::View::Velocity; return Showing::Other;
	case ui::kViewPressure: view = sim::View::Pressure; return Showing::Other;
	case ui::kViewObstacle: view = sim::View::Obstacle; return Showing::Other;
	case ui::kViewFlowMap: return Showing::FlowMap;
	default: return Showing::Result;  // 「キャッシュの状態」では、その上に重ねて描く
	}
}

// 「薄くなる時間」で、frame に残っている割合
double left_at(const Record& record, int frame) {
	double left = 1.0;
	for (int i = record.setup.begin + 1; i <= frame; i++) {
		const FrameParams& p = record.at(i);
		if (p.fade > 0.0) left *= keep_ratio(p.fade, make_stepping(record.setup, p).flow_time * (p.speed > 0.0 ? 1.0 : 0.0));
	}
	return left;
}

// 効かない設定を使っていたら、1回だけログに出す
void tell_useless(const OBJECT_INFO& object) {
	static bool told[2] = {};
	const auto& ui = ui::fluidize();
	const auto tell = [](bool& once, bool used, const wchar_t* text) {
		if (used && !once) log::info(L"「流体化」の%ls", text);
		once = once || used;
	};
	tell(told[0], ui.kind->value == ui::kBurn, L"「燃える」は、まだ動きません");
	tell(told[1], ui.emit->value && object.is_filter_object(), L"「絵を出し続ける」は、画面の全体に掛けたときは使いません（絵が画面をおおい続けて、流れた物が見えないため）");
}

// 掛けた絵を、そのまま通さないなら true を changed に入れる
bool paint(FILTER_PROC_VIDEO& video, Instance& inst, std::wstring& error) {
	const auto& ui = ui::fluidize();
	const OBJECT_INFO& object = *video.object;
	ID3D11Texture2D* const image = video.get_image_texture2d();
	if (!image) return true;  // 絵のない物
	sim::ComPtr<ID3D11Device> d3d;
	image->GetDevice(&d3d);
	D3D11_TEXTURE2D_DESC size{};
	image->GetDesc(&size);
	sim::Device::Texture& copy = inst.copy;
	{
		const std::lock_guard lock(gpu().mutex);
		auto& device = gpu().device;
		if (!device.attach(d3d.Get(), error)) return false;
		if ((inst.copied != device.generation() || copy.width != size.Width || copy.height != size.Height || copy.format != size.Format) && !device.create_texture(size.Width, size.Height, size.Format, copy, error)) return false;
		inst.copied = device.generation();
		const sim::StateScope scope(device);
		device.context()->CopyResource(copy.texture.Get(), image);
	}
	if (!inst.cloth.read(video, ui, inst.layers, image)) {
		error = L"オブジェクトの位置を読めない";
		return false;
	}
	sim::View view = sim::View::Result;
	const Showing showing = read_view(view);
	const bool plain = ui.view->value == ui::kViewResult, whole = ui.restore->value >= 100.0;
	const bool saving = host().saving();
	Instance::Work work;
	// 復元度が100%の間も、あとで下げたときに待たないように、少しずつ計算しておく
	if (!inst.calculate(video, saving, d3d.Get(), plain && whole, work, error)) return false;
	// 動き始める前と、復元度が100%のときは、元の絵に触らない（必ず元の絵と同じになる）
	if (plain && (whole || object.frame <= work.record->setup.begin)) return inst.show(work, nullptr, {}, error);

	if (!object.is_filter_object()) video.set_image_data(nullptr, inst.cloth.output().width, inst.cloth.output().height);
	const bool shown = inst.show(work, video.get_image_texture2d(), [&](sim::Simulation& s, ID3D11Texture2D* target, std::wstring& why) {
		auto& device = gpu().device;
		if (showing == Showing::Other) return inst.look.draw(device, s.solver(), s.state(), view, {}, target, why);
		sim::SheetLook look;
		look.picture = copy.srv.Get();
		look.width = copy.width;
		look.height = copy.height;
		look.pose = inst.cloth.seen();
		look.restore = showing == Showing::Result ? std::clamp(ui.restore->value / 100.0, 0.0, 1.0) : 0.0;
		look.left = inst.cloth.emits() ? 1.0 : left_at(*work.record, object.frame);	// 出し続けるときは、出した時から薄くしてある
		look.goes_on = object.is_filter_object();
		look.bleed = showing == Showing::Result ? ui.bleed->value / 100.0 : 0.0;
		look.edge = inst.cloth.edge();
		return inst.look.draw_sheet(device, s.solver(), s.state(), look, showing == Showing::FlowMap, target, why);
	}, error);
	inst.cloth.cancel(*video.param);
	return shown;
}

bool draw(FILTER_PROC_VIDEO* video) {
	auto* const effect = static_cast<Effect*>(video->userdata);
	const OBJECT_INFO& object = *video->object;
	if (!effect || video->scene->width <= 0 || video->scene->height <= 0 || object.width <= 0 || object.height <= 0) return true;
	tell_useless(object);
	Instance& inst = effect->of(object);
	if (inst.drawing) return true;	// この絵を使う別のレイヤーを、この計算の中で使っている
	const DrawingMark mark(inst.drawing);
	std::wstring error;
	const bool ok = paint(*video, inst, error);
	if (!ok && !inst.failed) log::error(L"「流体化」を描けない：%ls", error.c_str());
	inst.failed = !ok;
	anchors::place(*video, inst.items, !inst.cloth.around());
	return true;
}

// 例外は本体に返さない
bool func_proc_video(FILTER_PROC_VIDEO* video) {
	try {
		return draw(video);
	} catch (const std::exception& e) {
		log::error(L"「流体化」の描画を止めた：%hs", e.what());
		return false;
	}
}

void* func_create(int64_t effect_id) { return new Effect(effect_id, ui::fluidize_effect()); }
void func_destroy(int64_t, void* userdata) { delete static_cast<Effect*>(userdata); }

FILTER_PLUGIN_TABLE g_table = {
	FILTER_PLUGIN_TABLE::FLAG_VIDEO | FILTER_PLUGIN_TABLE::FLAG_FILTER | FILTER_PLUGIN_TABLE::FLAG_USERDATA,
	L"流体化",	// 保存される名前。公開名が変わっても変えない（docs/04）
	nullptr,
	L"流体化（" F2D_PRODUCT_TITLE L"） version " F2D_VERSION_STRING L" By yumditto",
	nullptr,  // 設定項目（fluidize_table で入れる）
	func_proc_video,
	nullptr,
	func_create,
	func_destroy,
};

} // namespace

FILTER_PLUGIN_TABLE* fluidize_table() {
	g_table.items = ui::fluidize_set().list;
	return &g_table;
}

} // namespace f2d

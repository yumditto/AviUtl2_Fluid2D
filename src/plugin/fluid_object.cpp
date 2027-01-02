// 「流体」。設定から流れを計算し、画面と同じ大きさの絵にして出す
#include <d3d11.h>

#include <exception>
#include <string>

#include "anchors.h"
#include "effects.h"
#include "f2d_version.h"
#include "host.h"
#include "instance.h"
#include "log.h"

namespace f2d {

namespace {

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

bool paint(FILTER_PROC_VIDEO& video, Instance& inst, std::wstring& error) {
	sim::ComPtr<ID3D11Device> device;
	if (ID3D11Texture2D* const target = video.get_image_texture2d()) target->GetDevice(&device);
	if (!device) {
		error = L"オブジェクトの画像がない";
		return false;
	}
	Instance::Work work;
	if (!inst.calculate(video, host().saving(), device.Get(), false, work, error)) return false;
	// 計算の間に本体の関数を呼んだので、画像は受け取り直す
	return inst.show(work, video.get_image_texture2d(), [&](sim::Simulation& s, ID3D11Texture2D* target, std::wstring& why) {
		return inst.look.draw(gpu().device, s.solver(), s.state(), read_view(), read_look(), target, why);
	}, error);
}

bool draw(FILTER_PROC_VIDEO* video) {
	auto* const effect = static_cast<Effect*>(video->userdata);
	const int w = video->scene->width, h = video->scene->height;
	if (!effect || w <= 0 || h <= 0) return false;
	Instance& inst = effect->of(*video->object);
	video->set_image_data(nullptr, w, h);
	if (inst.drawing) return true;	// 2つの「流体」が、お互いを発生源にしている。ここでは何も出さない
	const DrawingMark mark(inst.drawing);
	std::wstring error;
	const bool ok = paint(*video, inst, error);
	if (!ok) {
		if (!inst.failed) log::error(L"流体を描けない：%ls", error.c_str());
		video->clear_image_resource(L"object", PIXEL_RGBA(0, 0, 0, 0));
	}
	inst.failed = !ok;
	anchors::place(*video, inst.items);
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

void* func_create(int64_t effect_id) { return new Effect(effect_id, ui::fluid_effect()); }
void func_destroy(int64_t, void* userdata) { delete static_cast<Effect*>(userdata); }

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

} // namespace f2d

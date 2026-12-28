// 「流体」。S0：画面と同じ大きさの、発生源1の色の単色の絵を出す
#include <d3d11.h>

#include <exception>
#include <string>

#include "effects.h"
#include "f2d_version.h"
#include "host.h"
#include "items.h"
#include "log.h"
#include "sim/painter.h"
#if F2D_DIAG
#include "diag.h"
#endif

namespace f2d {

namespace {

struct Instance {
	int64_t effect_id = 0;
	sim::Painter painter;
	bool failed = false;  // 同じ失敗を毎フレームログに出さない
#if F2D_DIAG
	diag::FluidState diag;
#endif
};

struct Color {
	float v[4];	 // 乗算済みアルファ
};

Color screen_color() {
	const auto& ui = ui::fluid();
	const PIXEL_RGBA c = ui.source[0].color->value.get_color();
	const float gain = static_cast<float>(ui.exposure->value) / 255.0f;	 // 1を超えてもよい
	return { { static_cast<float>(c.r) * gain, static_cast<float>(c.g) * gain, static_cast<float>(c.b) * gain, 1.0f } };
}

bool paint(ID3D11Texture2D* target, Instance& inst, const Color& color, std::wstring& error) {
	if (!target) {
		error = L"オブジェクトの画像がない";
		return false;
	}
	sim::ComPtr<ID3D11Device> device;
	target->GetDevice(&device);
	const std::lock_guard lock(gpu().mutex);
	if (!gpu().device.attach(device.Get(), error)) return false;
	const sim::StateScope scope(gpu().device);
	const auto how = sim::Painter::can_write(target) ? sim::Handover::Direct : sim::Handover::Copy;
	return inst.painter.fill(gpu().device, target, color.v, how, error);
}

bool draw(FILTER_PROC_VIDEO* video) {
	auto* inst = static_cast<Instance*>(video->userdata);
	const int w = video->scene->width, h = video->scene->height;
	if (!inst || w <= 0 || h <= 0) return false;
#if F2D_DIAG
	const diag::CallScope call(video, diag::Effect::Fluid);
#endif
	Color color = screen_color();
#if F2D_DIAG
	diag::override_color(color.v);
#endif
	video->set_image_data(nullptr, w, h);
	std::wstring error;
	const bool ok = paint(video->get_image_texture2d(), *inst, color, error);
	if (!ok) {
		if (!inst->failed) log::error(L"流体を描けない：%ls", error.c_str());
		video->clear_image_resource(L"object", PIXEL_RGBA(0, 0, 0, 0));
	}
	inst->failed = !ok;
#if F2D_DIAG
	diag::fluid_frame(video, inst->diag);
#endif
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
	inst->effect_id = effect_id;
#if F2D_DIAG
	diag::on_create(diag::Effect::Fluid, effect_id);
#endif
	return inst;
}

void func_destroy(int64_t effect_id, void* userdata) {
	(void)effect_id;
#if F2D_DIAG
	diag::on_destroy(diag::Effect::Fluid, effect_id);
#endif
	const std::lock_guard lock(gpu().mutex);  // GPUの物を描画の途中で放さない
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

} // namespace f2d

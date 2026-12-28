// 「流体化」。S0：掛けた絵をそのまま通す
#include <exception>

#include "effects.h"
#include "f2d_version.h"
#include "host.h"
#include "items.h"
#include "log.h"
#if F2D_DIAG
#include "diag.h"
#endif

namespace f2d {

namespace {

struct Instance {
	int64_t effect_id = 0;
#if F2D_DIAG
	diag::FluidizeState diag;
#endif
};

bool func_proc_video(FILTER_PROC_VIDEO* video) {
	try {
#if F2D_DIAG
		const diag::CallScope call(video, diag::Effect::Fluidize);
		if (auto* inst = static_cast<Instance*>(video->userdata)) diag::fluidize_frame(video, inst->diag);
#else
		(void)video;
#endif
	} catch (const std::exception& e) {
		log::error(L"流体化の描画を止めた：%hs", e.what());
	}
	return true;
}

void* func_create(int64_t effect_id) {
	auto* inst = new Instance();
	inst->effect_id = effect_id;
#if F2D_DIAG
	diag::on_create(diag::Effect::Fluidize, effect_id);
#endif
	return inst;
}

void func_destroy(int64_t effect_id, void* userdata) {
	(void)effect_id;
#if F2D_DIAG
	diag::on_destroy(diag::Effect::Fluidize, effect_id);
#endif
	delete static_cast<Instance*>(userdata);
}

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

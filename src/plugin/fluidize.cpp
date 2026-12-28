// 「流体化」。S5で作るまでは、掛けた絵をそのまま通す
#include "effects.h"
#include "f2d_version.h"
#include "items.h"

namespace f2d {

namespace {

bool func_proc_video(FILTER_PROC_VIDEO*) { return true; }

FILTER_PLUGIN_TABLE g_table = {
	FILTER_PLUGIN_TABLE::FLAG_VIDEO | FILTER_PLUGIN_TABLE::FLAG_FILTER,
	L"流体化",	// 保存される名前。公開名が変わっても変えない（docs/04）
	nullptr,
	L"流体化（" F2D_PRODUCT_TITLE L"） version " F2D_VERSION_STRING L" By yumditto",
	nullptr,  // 設定項目（fluidize_table で入れる）
	func_proc_video,
	nullptr,
	nullptr,
	nullptr,
};

} // namespace

FILTER_PLUGIN_TABLE* fluidize_table() {
	g_table.items = ui::fluidize_set().list;
	return &g_table;
}

} // namespace f2d

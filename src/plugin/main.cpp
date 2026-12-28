//----------------------------------------------------------------------------------
//	Fluid2D（仮名）：2D流体プラグイン for AviUtl ExEdit2
//	1つの .aux2 で「流体」（メディアオブジェクト）と「流体化」（フィルタ効果）を登録する
//----------------------------------------------------------------------------------
#include "effects.h"
#include "f2d_version.h"
#include "host.h"
#include "log.h"
#include "sdk.h"
#if F2D_DIAG
#include "diag.h"
#endif

namespace {

COMMON_PLUGIN_TABLE g_plugin = {
	F2D_PRODUCT_TITLE,
	F2D_PRODUCT_TITLE L" version " F2D_VERSION_STRING L" By yumditto",
};

} // namespace

EXTERN_C __declspec(dllexport) void InitializeLogger(LOG_HANDLE* logger) { f2d::log::set_handle(logger); }

EXTERN_C __declspec(dllexport) void InitializeCache(CACHE_HANDLE* cache) { f2d::host().cache = cache; }

EXTERN_C __declspec(dllexport) bool InitializePlugin(DWORD version) {
	// ここで出したログは、ログ画面に出ないことがある（AutoFillの実機）。番号を覚えて、最初の描画で出す
	f2d::host().version = version;
	return true;
}

// 必要な本体の番号。確かめ済みの v2.1.22 = 2012200 にしておき、v2.1.24 が 2012400 だとログで分かったら上げる（docs/05 #17）
EXTERN_C __declspec(dllexport) DWORD RequiredVersion() { return 2012200; }

EXTERN_C __declspec(dllexport) void UninitializePlugin() {
#if F2D_DIAG
	f2d::diag::shutdown();
#endif
	const std::lock_guard lock(f2d::gpu().mutex);
	f2d::gpu().device.reset();
}

EXTERN_C __declspec(dllexport) COMMON_PLUGIN_TABLE* GetCommonPluginTable(void) { return &g_plugin; }

EXTERN_C __declspec(dllexport) void RegisterPlugin(HOST_APP_TABLE* app) {
	app->register_filter_plugin(f2d::fluid_table());
	app->register_filter_plugin(f2d::fluidize_table());
	f2d::host().edit = app->create_edit_handle();
#if F2D_DIAG
	f2d::diag::register_events(app);
#endif
}

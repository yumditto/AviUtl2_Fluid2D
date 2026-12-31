//----------------------------------------------------------------------------------
//	Fluid2D（仮名）：2D流体プラグイン for AviUtl ExEdit2
//	1つの .aux2 で「流体」（メディアオブジェクト）と「流体化」（フィルタ効果）を登録する
//----------------------------------------------------------------------------------
#include "effects.h"
#include "f2d_version.h"
#include "host.h"
#include "log.h"
#include "precompute.h"
#include "redraw.h"
#include "sdk.h"
#include "selfcheck.h"

namespace {

COMMON_PLUGIN_TABLE g_plugin = {
	F2D_PRODUCT_TITLE,
	F2D_PRODUCT_TITLE L" version " F2D_VERSION_STRING L" By yumditto",
};

} // namespace

EXTERN_C __declspec(dllexport) void InitializeLogger(LOG_HANDLE* logger) { f2d::log::set_handle(logger); }

EXTERN_C __declspec(dllexport) void InitializeCache(CACHE_HANDLE* cache) { f2d::host().cache = cache; }

EXTERN_C __declspec(dllexport) bool InitializePlugin(DWORD version) {
	(void)version;
	return true;
}

// 必要な本体の番号。v2.1.24 = 2012400（docs/05 #17）
EXTERN_C __declspec(dllexport) DWORD RequiredVersion() { return 2012400; }

EXTERN_C __declspec(dllexport) void UninitializePlugin() {
	f2d::selfcheck::stop();
	f2d::precompute::stop();
	f2d::redraw::stop();
	const std::lock_guard lock(f2d::gpu().mutex);
	f2d::gpu().device.reset();
}

EXTERN_C __declspec(dllexport) COMMON_PLUGIN_TABLE* GetCommonPluginTable(void) { return &g_plugin; }

EXTERN_C __declspec(dllexport) void RegisterPlugin(HOST_APP_TABLE* app) {
	app->register_filter_plugin(f2d::fluid_table());
	app->register_filter_plugin(f2d::fluidize_table());
	app->register_clear_cache_handler([](EDIT_SECTION*) { f2d::clear_all_fluids(); });  // 本体の「キャッシュを破棄」
	f2d::host().edit = app->create_edit_handle();
	f2d::redraw::start();
	f2d::precompute::start();
}

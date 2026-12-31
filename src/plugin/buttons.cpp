#include "buttons.h"

#include "effects.h"
#include "log.h"
#include "precompute.h"
#include "selfcheck.h"

namespace f2d::buttons {

namespace {
void not_yet(const wchar_t* label) { log::info(L"ボタン「%ls」：まだ動きません", label); }
} // namespace

void on_apply_preset(EDIT_SECTION*, OBJECT_HANDLE, LPCWSTR, LPCWSTR) { not_yet(L"適用"); }
void on_reset_group(EDIT_SECTION*, OBJECT_HANDLE, LPCWSTR, LPCWSTR) { not_yet(L"初期値に戻す"); }
void on_precompute(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	const EFFECT_HANDLE handle = edit->find_effect(object, effect);
	const int64_t id = handle ? edit->get_effect_id(handle) : 0;
	if (is_fluid(id)) precompute::toggle(*edit, object, id);
	else not_yet(L"事前計算");  // 「流体化」と、まだ描かれていない「流体」
}
void on_clear_cache(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	const EFFECT_HANDLE handle = edit->find_effect(object, effect);
	selfcheck::start();
	if (!handle || !clear_fluid(edit->get_effect_id(handle))) log::info(L"消すキャッシュはありません");
}

} // namespace f2d::buttons

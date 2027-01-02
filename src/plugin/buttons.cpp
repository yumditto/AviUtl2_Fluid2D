#include "buttons.h"

#include "effects.h"
#include "log.h"
#include "precompute.h"
#include "presets.h"

namespace f2d::buttons {

namespace {
void not_yet(const wchar_t* label) { log::info(L"ボタン「%ls」：まだ動きません", label); }
} // namespace

void on_apply_preset(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	if (const EFFECT_HANDLE handle = edit->find_effect(object, effect)) presets::apply(*edit, handle);
}
void on_reset_group(EDIT_SECTION*, OBJECT_HANDLE, LPCWSTR, LPCWSTR) { not_yet(L"初期値に戻す"); }
void on_precompute(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	const EFFECT_HANDLE handle = edit->find_effect(object, effect);
	const int64_t id = handle ? edit->get_effect_id(handle) : 0;
	if (has_effect(id)) precompute::toggle(*edit, object, id);
	else log::info(L"事前計算を始められない：まだ描かれていません");
}
void on_clear_cache(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR) {
	const EFFECT_HANDLE handle = edit->find_effect(object, effect);
	if (!handle || !clear_effect(edit->get_effect_id(handle))) log::info(L"消すキャッシュはありません");
}

} // namespace f2d::buttons

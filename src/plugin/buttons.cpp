#include "buttons.h"

#include "log.h"

namespace f2d::buttons {

namespace {
void not_yet(const wchar_t* label) { log::info(L"ボタン「%ls」：まだ動きません（S0は項目を並べただけです）", label); }
} // namespace

void on_apply_preset(EDIT_SECTION*, OBJECT_HANDLE, LPCWSTR, LPCWSTR) { not_yet(L"適用"); }
void on_reset_group(EDIT_SECTION*, OBJECT_HANDLE, LPCWSTR, LPCWSTR) { not_yet(L"初期値に戻す"); }
void on_precompute(EDIT_SECTION*, OBJECT_HANDLE, LPCWSTR, LPCWSTR) { not_yet(L"事前計算"); }
void on_clear_cache(EDIT_SECTION*, OBJECT_HANDLE, LPCWSTR, LPCWSTR) { not_yet(L"キャッシュを消す"); }

} // namespace f2d::buttons

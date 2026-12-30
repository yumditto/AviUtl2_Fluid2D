// 設定欄のボタン
#pragma once
#include "sdk.h"

namespace f2d::buttons {

// 「キャッシュを消す」のほかは、まだ、押すとログに出すだけ
void on_apply_preset(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);
void on_reset_group(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);
void on_precompute(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);
void on_clear_cache(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);

} // namespace f2d::buttons

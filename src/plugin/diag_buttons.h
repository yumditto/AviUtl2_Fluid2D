// 診断のボタン（S0だけ）。結果はログに「[診断 #番号]」で出す。番号は docs/05_未確認事項.md の番号
#pragma once
#include "sdk.h"

namespace f2d::diag {

// 次に「流体」が描かれたとき、まとめて調べる（#4・#6・#8・#9・#10・#14）
void on_run_button(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);
// 自分のオブジェクトを先頭から順に描かせる（#7）
void on_render_order_button(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);
// 描き直しの頼み方を1つずつ試す（#11）
void on_redraw_button(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);

} // namespace f2d::diag

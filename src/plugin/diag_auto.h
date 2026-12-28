// 診断のボタン（S0だけ）
#pragma once
#include "sdk.h"

namespace f2d::diag {

// 確かめるための図形と文字を空いたレイヤーに置き、順に描かせて調べ、片付けて、結果をコピーする（#4・#6・#8・#9・#11・#16）
void on_auto_button(EDIT_SECTION* edit, OBJECT_HANDLE object, LPCWSTR effect, LPCWSTR item);

} // namespace f2d::diag

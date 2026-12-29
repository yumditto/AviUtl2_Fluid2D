// 途中の絵を出したあとに、本体に描き直しを頼む。カーソルを同じ位置に置き直すと描き直される（docs/05 #11）
#pragma once

namespace f2d::redraw {

void start();  // メインスレッドで、始めに1回
void ask();	   // どのスレッドからでもよい。すぐに戻る
void stop();   // 終わるときに、メインスレッドで

} // namespace f2d::redraw

// 確認用（v0.3.6 だけ）：同じ入力から同じ1フレームを何度も計算し、毎回1ビットも違わないかを調べて、ログに出す
#pragma once

namespace f2d::selfcheck {

// 始める。動いている間は何もしない。メインスレッドで呼ぶ
void start();
// やめて、終わるまで待つ
void stop();

} // namespace f2d::selfcheck

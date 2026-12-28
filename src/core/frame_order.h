// 描画に呼ばれたフレームの順番を数える（書き出しが先頭から順に来るかを見るため。docs/05 #3・#7）
#pragma once
#include <cstdint>
#include <set>
#include <string>
#include <vector>

namespace f2d {

class FrameOrder {
public:
	void add(int frame, uint32_t thread);

	int calls = 0;
	int next = 0;	   // 1つ先に進んだ
	int same = 0;	   // 同じフレーム
	int skip = 0;	   // 2つ以上先
	int back = 0;	   // 前に戻った
	std::set<uint32_t> threads;

	// 例："0-35, 40-81, 12"。長いときは max_runs 個で切って "..." を付ける
	std::string runs(int max_runs) const;

private:
	struct Run {
		int first, last;
	};
	std::vector<Run> runs_;	 // 1つずつ進んだ範囲
	int last_ = 0;
};

} // namespace f2d

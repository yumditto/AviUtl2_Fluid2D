// 絵の上に重ねる表示：「計算中」の帯と、キャッシュの状態。CPUで描いて、絵に写す
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "sim/device.h"

namespace f2d::overlay {

// 絵の下の端の帯。gpu().mutex を持って呼ぶ
// 「計算中 210 / 600」のように、name と、進んだ分の棒
void draw_progress(sim::Device& device, ID3D11Texture2D* target, const std::wstring& name, int done, int total);
// 絵が正しくないことを知らせる文
void draw_warning(sim::Device& device, ID3D11Texture2D* target, const std::wstring& text);

enum class Held : uint8_t { None, Memory, Vram };
struct Cache {
	std::vector<Held> held;	 // オブジェクトの始まりから終わりまで、フレームごとの置き場所
	int now = 0;			 // 今のフレーム
	std::wstring vram, memory, compared;
};
// 絵の上の端に、どのフレームが残っているかの棒と、量
void draw_cache(sim::Device& device, ID3D11Texture2D* target, const Cache& cache);

} // namespace f2d::overlay

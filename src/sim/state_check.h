// 本体の描画の状態が、計算の前と後で同じかを見る（docs/05 #2）
#pragma once
#include <d3d11.h>

#include <string>
#include <vector>

namespace f2d::sim {

class StateSnapshot {
public:
	void capture(ID3D11DeviceContext* context);
	// 違う所の名前。同じなら空
	std::wstring diff(const StateSnapshot& after) const;

private:
	struct Entry {
		const wchar_t* name;
		std::vector<unsigned char> bytes;
	};
	// 比べるだけなので、参照は持たない
	std::vector<Entry> entries_;
};

} // namespace f2d::sim

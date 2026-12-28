#include "host.h"

namespace f2d {

Host& host() {
	static Host h;
	return h;
}

Gpu& gpu() {
	static Gpu* g = new Gpu();	// 効果のデータより先に消えないように、消さない（中身は UninitializePlugin で放す）
	return *g;
}

} // namespace f2d

#include "core/half.h"

#include <algorithm>
#include <bit>

namespace f2d {

float half_to_float(uint16_t h) {
	const uint32_t sign = static_cast<uint32_t>(h & 0x8000u) << 16;
	const uint32_t exponent = (h >> 10) & 0x1fu;
	const uint32_t mantissa = h & 0x3ffu;
	if (exponent == 0) {  // 0 と非正規化数
		const float v = static_cast<float>(mantissa) / 16777216.0f;	 // 2^-24
		return sign ? -v : v;
	}
	const uint32_t e = exponent == 31 ? 255u : exponent + 112u;
	return std::bit_cast<float>(sign | (e << 23) | (mantissa << 13));
}

uint16_t float_to_half(float v) {
	if (!(v >= 1.0f / 16384.0f)) return 0;	// 2^-14 より小さい値と NaN
	const uint32_t bits = std::bit_cast<uint32_t>(std::min(v, 1.0f)) + 0x1000u;	 // 四捨五入
	return static_cast<uint16_t>((bits >> 13) - (112u << 10));
}

} // namespace f2d

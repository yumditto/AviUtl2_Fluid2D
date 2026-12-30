// 本体とやり取りする文字列（UTF-8 と UTF-16）
#pragma once
#include <string>

#include "sdk.h"

namespace f2d {

inline std::wstring widen(const std::string& s) {
	const int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
	std::wstring w(static_cast<size_t>(n > 0 ? n : 1), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), n);
	w.pop_back();
	return w;
}

inline std::string narrow(LPCWSTR w) {
	const int n = w ? WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr) : 0;
	std::string s(static_cast<size_t>(n > 0 ? n : 1), '\0');
	if (n > 0) WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
	s.pop_back();
	return s;
}

} // namespace f2d

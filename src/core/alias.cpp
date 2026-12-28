#include "core/alias.h"

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace f2d {

namespace {

constexpr std::string_view kEffectPrefix = "effect.";
constexpr std::string_view kEffectName = "effect.name";

} // namespace

Alias parse_alias(std::string_view text) {
	Alias out;
	std::string section;
	std::vector<AliasItem> items;
	auto flush = [&] {
		const auto name = std::find_if(items.begin(), items.end(), [](const AliasItem& i) { return i.key == kEffectName; });
		if (name == items.end()) {
			out.head.insert(out.head.end(), items.begin(), items.end());
		} else {
			AliasEffect e{ section, name->value, {} };
			for (auto& i : items)
				if (i.key.rfind(kEffectPrefix, 0) != 0) e.items.push_back(std::move(i));
			out.effects.push_back(std::move(e));
		}
		items.clear();
	};
	while (!text.empty()) {
		const size_t end = text.find('\n');
		std::string_view line = text.substr(0, end);
		text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
		if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
		if (line.empty()) continue;
		if (line.front() == '[' && line.back() == ']') {
			flush();
			section = std::string(line.substr(1, line.size() - 2));
			continue;
		}
		const size_t eq = line.find('=');
		if (eq == std::string_view::npos) continue;
		items.push_back({ std::string(line.substr(0, eq)), std::string(line.substr(eq + 1)) });
	}
	flush();
	return out;
}

bool looks_like_path(std::string_view v) {
	const bool drive = v.size() >= 3 && std::isalpha(static_cast<unsigned char>(v[0])) && v[1] == ':' && (v[2] == '\\' || v[2] == '/');
	return drive || v.rfind("\\\\", 0) == 0;
}

std::string value_for_log(std::string_view v, size_t max_bytes) {
	if (looks_like_path(v)) {
		const size_t dot = v.rfind('.');
		const size_t slash = v.find_last_of("\\/");
		const bool has_ext = dot != std::string_view::npos && (slash == std::string_view::npos || dot > slash) && v.size() - dot <= 8;
		return "(ファイル)" + (has_ext ? std::string(v.substr(dot)) : std::string());
	}
	if (v.size() <= max_bytes) return std::string(v);
	// 文字の途中で切らない
	size_t n = max_bytes;
	while (n > 0 && (static_cast<unsigned char>(v[n]) & 0xc0) == 0x80) n--;
	return std::string(v.substr(0, n)) + "…";
}

std::string number_like(double value, std::string_view like) {
	int digits = 2;
	size_t i = 0;
	while (i < like.size() && !std::isdigit(static_cast<unsigned char>(like[i]))) i++;
	if (i < like.size()) {
		while (i < like.size() && std::isdigit(static_cast<unsigned char>(like[i]))) i++;
		digits = 0;
		if (i < like.size() && like[i] == '.')
			for (i++; i < like.size() && std::isdigit(static_cast<unsigned char>(like[i])); i++) digits++;
	}
	char buffer[64];
	std::snprintf(buffer, sizeof(buffer), "%.*f", std::min(digits, 6), value);
	return buffer;
}

unsigned long long hash_text(std::string_view text) {
	unsigned long long h = 14695981039346656037ull;
	for (char c : text) h = (h ^ static_cast<unsigned char>(c)) * 1099511628211ull;
	return h;
}

} // namespace f2d

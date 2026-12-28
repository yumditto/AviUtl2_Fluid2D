#include "log.h"

#include <atomic>
#include <cstdarg>
#include <cwchar>
#include <iterator>

#include "f2d_version.h"

namespace f2d::log {

namespace {

LOG_HANDLE* g_handle = nullptr;
std::atomic<Tap> g_tap{ nullptr };

enum class Level { Info, Verbose, Warn, Error };

void write(Level level, const wchar_t* format, va_list args) {
	if (!g_handle) return;
	constexpr size_t kSize = 1024;
	constexpr wchar_t kPrefix[] = L"[" F2D_PRODUCT_TITLE L"] ";
	constexpr size_t kPrefixLength = std::size(kPrefix) - 1;
	wchar_t buffer[kSize];
	std::wmemcpy(buffer, kPrefix, kPrefixLength + 1);
	if (std::vswprintf(buffer + kPrefixLength, kSize - kPrefixLength, format, args) < 0) buffer[kSize - 1] = L'\0';
	if (const Tap tap = g_tap) tap(buffer);
	switch (level) {
	case Level::Info:
		if (g_handle->info) g_handle->info(g_handle, buffer);
		break;
	case Level::Verbose:
		if (g_handle->verbose) g_handle->verbose(g_handle, buffer);
		break;
	case Level::Warn:
		if (g_handle->warn) g_handle->warn(g_handle, buffer);
		break;
	case Level::Error:
		if (g_handle->error) g_handle->error(g_handle, buffer);
		break;
	}
}

} // namespace

void set_handle(LOG_HANDLE* handle) { g_handle = handle; }
void set_tap(Tap tap) { g_tap = tap; }

void info(const wchar_t* format, ...) {
	va_list args;
	va_start(args, format);
	write(Level::Info, format, args);
	va_end(args);
}

void verbose(const wchar_t* format, ...) {
	va_list args;
	va_start(args, format);
	write(Level::Verbose, format, args);
	va_end(args);
}

void warn(const wchar_t* format, ...) {
	va_list args;
	va_start(args, format);
	write(Level::Warn, format, args);
	va_end(args);
}

void error(const wchar_t* format, ...) {
	va_list args;
	va_start(args, format);
	write(Level::Error, format, args);
	va_end(args);
}

} // namespace f2d::log

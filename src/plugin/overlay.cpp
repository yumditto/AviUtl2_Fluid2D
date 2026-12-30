#include "overlay.h"

#include <windows.h>

#include <algorithm>
#include <array>

#include "core/half.h"

namespace f2d::overlay {

namespace {

constexpr COLORREF kBack = RGB(24, 26, 32), kText = RGB(240, 240, 240), kBar = RGB(38, 84, 140), kWarning = RGB(150, 62, 30);
constexpr COLORREF kEmpty = RGB(60, 63, 72), kMemory = RGB(214, 150, 50), kVram = RGB(70, 160, 240), kNow = RGB(255, 255, 255);

// 不透明な小さい絵。文字は GDI で描く
class Canvas {
public:
	Canvas(int width, int height) : width_(width), height_(height), dc_(CreateCompatibleDC(nullptr)) {
		BITMAPINFO info{};
		info.bmiHeader.biSize = sizeof(info.bmiHeader);
		info.bmiHeader.biWidth = width;
		info.bmiHeader.biHeight = -height;	// 上から下へ
		info.bmiHeader.biPlanes = 1;
		info.bmiHeader.biBitCount = 32;
		void* bits = nullptr;
		bitmap_ = CreateDIBSection(dc_, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
		if (!dc_ || !bitmap_) return;
		pixels_ = static_cast<const uint8_t*>(bits);
		SelectObject(dc_, bitmap_);
		SetBkMode(dc_, TRANSPARENT);
		SetTextColor(dc_, kText);
		fill(0, 0, width, height, kBack);
	}
	~Canvas() {
		if (dc_) DeleteDC(dc_);	 // 選んでいる物は消せないので、先に消す
		if (font_) DeleteObject(font_);
		if (bitmap_) DeleteObject(bitmap_);
	}
	Canvas(const Canvas&) = delete;
	Canvas& operator=(const Canvas&) = delete;

	// 文字を書く前に、1回だけ呼ぶ
	void set_font(int height) {
		font_ = CreateFontW(-height, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, SHIFTJIS_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY,
							DEFAULT_PITCH, L"Yu Gothic UI");
		if (font_) SelectObject(dc_, font_);
	}
	void fill(int left, int top, int right, int bottom, COLORREF color) {
		const RECT r{ left, top, right, bottom };
		SetDCBrushColor(dc_, color);
		FillRect(dc_, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
	}
	// 縦は top〜bottom の真ん中に書き、右の端の位置を返す
	int text(int left, int top, int right, int bottom, const std::wstring& s, UINT align = DT_LEFT) {
		RECT r{ left, top, right, bottom };
		DrawTextW(dc_, s.c_str(), -1, &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
		SIZE size{};
		GetTextExtentPoint32W(dc_, s.c_str(), static_cast<int>(s.size()), &size);
		return left + size.cx;
	}

	// target の (0, top) から写す
	void copy_to(sim::Device& device, ID3D11Texture2D* target, int top) const {
		if (!pixels_) return;
		GdiFlush();
		static const auto to_half = [] {
			std::array<uint16_t, 256> table{};
			for (size_t i = 0; i < table.size(); i++) table[i] = float_to_half(static_cast<float>(i) / 255.0f);
			return table;
		}();
		const size_t count = static_cast<size_t>(width_) * static_cast<size_t>(height_);
		std::vector<uint16_t> image(count * 4);
		for (size_t i = 0; i < count; i++) {
			for (size_t c = 0; c < 3; c++) image[i * 4 + c] = to_half[pixels_[i * 4 + 2 - c]];	// 青・緑・赤の順
			image[i * 4 + 3] = to_half[255];
		}
		const D3D11_BOX box{ 0, static_cast<UINT>(top), 0, static_cast<UINT>(width_), static_cast<UINT>(top + height_), 1 };
		device.context()->UpdateSubresource(target, 0, &box, image.data(), static_cast<UINT>(width_) * 8, 0);
	}

private:
	int width_, height_;
	HDC dc_;
	HBITMAP bitmap_ = nullptr;
	HFONT font_ = nullptr;
	const uint8_t* pixels_ = nullptr;
};

// 重ねられる絵の大きさ。本体の画像の形式（16bitの小数4つ）でなければ、重ねない
bool size_of(ID3D11Texture2D* target, int& width, int& height) {
	D3D11_TEXTURE2D_DESC d{};
	target->GetDesc(&d);
	width = static_cast<int>(d.Width);
	height = static_cast<int>(d.Height);
	return d.Format == DXGI_FORMAT_R16G16B16A16_FLOAT && d.Usage == D3D11_USAGE_DEFAULT;
}

int line_height(int width, int height) { return std::max(std::min(width, height) / 22, 16); }

// 下の端の帯。左から part（0〜1）までを color で塗る
void draw_band(sim::Device& device, ID3D11Texture2D* target, const std::wstring& text, double part, COLORREF color) {
	int w = 0, h = 0;
	if (!size_of(target, w, h)) return;
	const int band = std::min(line_height(w, h) * 5 / 4, h);
	Canvas c(w, band);
	c.fill(0, 0, static_cast<int>(w * part), band, color);
	c.set_font(band * 3 / 5);
	c.text(0, 0, w, band, text, DT_CENTER);
	c.copy_to(device, target, h - band);
}

} // namespace

void draw_progress(sim::Device& device, ID3D11Texture2D* target, const std::wstring& name, int done, int total) {
	draw_band(device, target, name + L" " + std::to_wstring(done) + L" / " + std::to_wstring(total), static_cast<double>(done) / std::max(total, 1), kBar);
}

void draw_warning(sim::Device& device, ID3D11Texture2D* target, const std::wstring& text) { draw_band(device, target, text, 1.0, kWarning); }

void draw_cache(sim::Device& device, ID3D11Texture2D* target, const Cache& cache) {
	int w = 0, h = 0;
	if (!size_of(target, w, h) || cache.held.empty()) return;
	const int line = line_height(w, h), edge = line / 3;
	const int panel = std::min(line * 3 + edge * 3, h), bar = edge + line;
	Canvas c(w, panel);
	const int frames = static_cast<int>(cache.held.size()), span = std::max(w - edge * 2, 1);
	const auto x_of = [&](int frame) { return edge + static_cast<int>(static_cast<long long>(span) * frame / frames); };
	// 1画素に何フレームも入るときは、残っているフレームの色を出す
	std::vector<Held> columns(static_cast<size_t>(span), Held::None);
	for (int f = 0; f < frames; f++)
		for (int x = x_of(f) - edge; x < std::max(x_of(f + 1), x_of(f) + 1) - edge && x < span; x++)
			columns[static_cast<size_t>(x)] = std::max(columns[static_cast<size_t>(x)], cache.held[static_cast<size_t>(f)]);
	const auto color = [](Held held) { return held == Held::Vram ? kVram : held == Held::Memory ? kMemory : kEmpty; };
	for (int from = 0; from < span;) {
		int to = from + 1;
		while (to < span && columns[static_cast<size_t>(to)] == columns[static_cast<size_t>(from)]) to++;
		c.fill(edge + from, edge, edge + to, bar, color(columns[static_cast<size_t>(from)]));
		from = to;
	}
	const int now = x_of(std::clamp(cache.now, 0, frames - 1)), thick = std::max(line / 12, 1);
	c.fill(now, edge / 2, now + thick, bar + edge / 2, kNow);
	// 色の見本と、量
	c.set_font(line * 3 / 5);
	int x = edge, top = bar + edge / 2;
	const auto sample = [&](Held held, const std::wstring& s) {
		const int side = line / 2;
		c.fill(x, top + (line - side) / 2, x + side, top + (line + side) / 2, color(held));
		x = c.text(x + side + edge / 2, top, w, top + line, s) + line;
	};
	sample(Held::Vram, cache.vram);
	sample(Held::Memory, cache.memory);
	c.text(edge, top + line, w, top + line * 2, cache.compared);
	c.copy_to(device, target, 0);
}

} // namespace f2d::overlay

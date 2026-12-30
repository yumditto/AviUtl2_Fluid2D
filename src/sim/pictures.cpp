#include "sim/pictures.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include "core/half.h"
#include "shaders/resample_cs.h"

namespace f2d::sim {

namespace {

// 本体の画像を読めるようにする
bool view_of(Device& device, ID3D11Texture2D* image, ComPtr<ID3D11ShaderResourceView>& out, UINT& width, UINT& height, std::wstring& error) {
	D3D11_TEXTURE2D_DESC d{};
	image->GetDesc(&d);
	width = d.Width;
	height = d.Height;
	const HRESULT hr = device.device()->CreateShaderResourceView(image, nullptr, &out);
	if (FAILED(hr)) error = hr_text(L"別のレイヤーの絵を読めない", hr);
	return SUCCEEDED(hr);
}

size_t pixel_bytes(DXGI_FORMAT f) { return f == DXGI_FORMAT_R8_UNORM ? 1 : 4; }

} // namespace

bool Resampler::run(Device& device, ID3D11ShaderResourceView* from, UINT from_height, std::optional<Channel> channel, const Axis& x, const Axis& y, DXGI_FORMAT format, Device::Texture& out,
					std::wstring& error) {
	if (generation_ != device.generation()) {
		*this = {};
		if (!device.create_compute(g_resample_cs, sizeof(g_resample_cs), shader_, error)) return false;
		generation_ = device.generation();
	}
	const auto fit = [&](Device::Texture& t, UINT width, UINT height, DXGI_FORMAT f) { return (t.width == width && t.height == height && t.format == f) || device.create_texture(width, height, f, t, error); };
	if (!fit(across_, x.count, from_height, DXGI_FORMAT_R16G16B16A16_FLOAT) || !fit(out, x.count, y.count, format)) return false;
	const auto pass = [&](ID3D11ShaderResourceView* in, const Device::Texture& to, const Axis& a, bool across, int pick) {
		constexpr int kMost = 64;  // 片側で読む画素の数の目安。これより広いときは、間を飛ばす
		struct {  // resample_cs.hlsl の Resample と同じ並び
			int32_t axis[2], count[2];
			float start, pitch, reach;
			int32_t pick, stride, unused[3];
		} c{};
		static_assert(sizeof(c) == 48);
		c.axis[across ? 0 : 1] = 1;
		c.count[0] = static_cast<int32_t>(to.width);
		c.count[1] = static_cast<int32_t>(to.height);
		c.start = a.start;
		c.pitch = a.pitch;
		c.reach = std::max({ a.blur, a.pitch, 1.0f });
		c.pick = pick;
		c.stride = std::max(static_cast<int32_t>(c.reach) / kMost, 1);
		ComPtr<ID3D11Buffer> constants;
		if (!device.create_constants(&c, sizeof(c), constants, error)) return false;
		sim::run(device, { shader_.Get(), { constants.Get() }, { in }, to.uav.Get(), groups_of(to.width), groups_of(to.height) });
		return true;
	};
	const int pick = !channel ? 0 : *channel == Channel::Alpha ? 1 : *channel == Channel::Luma ? 2 : 3;
	return pass(from, across_, x, true, pick) && pass(across_.srv.Get(), out, y, false, 0);
}

void Pictures::ready(Device& device) {
	if (generation_ == device.generation()) return;
	entries_.clear();  // 前のデバイスの物は使えない
	waiting_.clear();
	small_ = {};
	generation_ = device.generation();
}

double Pictures::bytes() const {
	double sum = 0.0;
	for (const auto& [id, e] : entries_) sum += static_cast<double>(e.memory.width) * e.memory.height * static_cast<double>(pixel_bytes(e.memory.format));
	return sum;
}

bool Pictures::shrink_to_thumb(Device& device, ID3D11Texture2D* image, Channel channel, Device::Texture& out) {
	ComPtr<ID3D11ShaderResourceView> view;
	UINT w = 0, h = 0;
	std::wstring error;	 // 見比べられないだけなので、続ける
	if (!view_of(device, image, view, w, h, error)) return false;
	const auto axis = [](UINT size) {
		const float pitch = static_cast<float>(size) / static_cast<float>(kThumb);
		return Resampler::Axis{ kThumb, pitch * 0.5f, pitch };
	};
	if (!resampler_.run(device, view.Get(), h, channel, axis(w), axis(h), DXGI_FORMAT_R16G16B16A16_FLOAT, small_, error) ||
		!device.create_texture(kThumb, kThumb, small_.format, out, error, Device::Place::Memory))
		return false;
	device.context()->CopyResource(out.texture.Get(), small_.texture.Get());
	return true;
}

bool Pictures::add(Device& device, uint64_t id, ID3D11Texture2D* image, Channel channel, double shrink, int drop_first, std::wstring& error) {
	ready(device);
	ComPtr<ID3D11ShaderResourceView> view;
	UINT w = 0, h = 0;
	if (!view_of(device, image, view, w, h, error)) return false;
	const auto axis = [&](UINT size) {
		const UINT count = std::clamp(static_cast<UINT>(std::ceil(size / std::max(shrink, 1.0))), 1u, 4096u);
		const float pitch = static_cast<float>(size) / static_cast<float>(count);
		return Resampler::Axis{ count, pitch * 0.5f, pitch };
	};
	Entry e;
	const DXGI_FORMAT format = channel == Channel::Color ? DXGI_FORMAT_R8G8B8A8_UNORM : DXGI_FORMAT_R8_UNORM;
	if (!resampler_.run(device, view.Get(), h, channel, axis(w), axis(h), format, e.picture.texture, error)) return false;
	if (!device.create_texture(e.picture.texture.width, e.picture.texture.height, format, e.memory, error, Device::Place::Memory)) return false;
	device.context()->CopyResource(e.memory.texture.Get(), e.picture.texture.texture.Get());
	shrink_to_thumb(device, image, channel, e.thumb);
	e.picture.width = static_cast<float>(w);
	e.picture.height = static_cast<float>(h);
	e.picture.channel = channel;
	e.drop_first = drop_first;
	e.used = ++clock_;
	entries_[id] = std::move(e);
	trim();
	return true;
}

void Pictures::trim() {
	// VRAMには、最近使った物だけを残す
	std::vector<Entry*> held;
	for (auto& [id, e] : entries_)
		if (e.picture.texture.texture) held.push_back(&e);
	if (held.size() > kInVram) {
		std::sort(held.begin(), held.end(), [](const Entry* a, const Entry* b) { return a->used > b->used; });
		for (size_t i = kInVram; i < held.size(); i++) held[i]->picture.texture = {};
	}
	for (double now = bytes(); now > limit_;) {
		auto worst = entries_.end();
		for (auto i = entries_.begin(); i != entries_.end(); ++i)
			if (i->second.used <= clock_ - kKeep && (worst == entries_.end() || std::pair(i->second.drop_first, i->second.used) < std::pair(worst->second.drop_first, worst->second.used))) worst = i;
		if (worst == entries_.end()) return;
		const auto& m = worst->second.memory;
		now -= static_cast<double>(m.width) * m.height * static_cast<double>(pixel_bytes(m.format));
		entries_.erase(worst);
	}
}

bool Pictures::keep(uint64_t id) {
	const auto i = entries_.find(id);
	if (i == entries_.end()) return false;
	i->second.used = ++clock_;
	return true;
}

const Pictures::Picture* Pictures::find(Device& device, uint64_t id) {
	ready(device);
	const auto i = entries_.find(id);
	if (i == entries_.end()) return nullptr;
	Entry& e = i->second;
	e.used = ++clock_;
	if (!e.picture.texture.texture) {
		std::wstring error;
		if (!device.create_texture(e.memory.width, e.memory.height, e.memory.format, e.picture.texture, error)) return nullptr;
		device.context()->CopyResource(e.picture.texture.texture.Get(), e.memory.texture.Get());
		trim();
	}
	return &e.picture;
}

void Pictures::compare(Device& device, uint64_t id, ID3D11Texture2D* image) {
	ready(device);
	const auto i = entries_.find(id);
	if (i == entries_.end() || !i->second.thumb.texture || waiting_.size() >= kWaiting) return;
	Waiting w{ id, i->second.thumb, {} };
	if (shrink_to_thumb(device, image, i->second.picture.channel, w.seen)) waiting_.push_back(std::move(w));
}

std::vector<Pictures::Compared> Pictures::collect(Device& device, bool wait) {
	ready(device);
	std::vector<Compared> out;
	while (!waiting_.empty()) {
		const Waiting& w = waiting_.front();
		// 後に作った物が読めれば、先に作った物も読める
		std::array<std::array<uint16_t, kThumb * kThumb * 4>, 2> values{};
		const Device::Texture* const both[2] = { &w.seen, &w.held };
		bool readable = true;
		for (size_t k = 0; k < 2; k++) {
			D3D11_MAPPED_SUBRESOURCE m{};
			const HRESULT hr = device.context()->Map(both[k]->texture.Get(), 0, D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
			if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return out;
			readable = readable && SUCCEEDED(hr);
			if (FAILED(hr)) continue;
			for (size_t y = 0; y < kThumb; y++) std::memcpy(values[k].data() + y * kThumb * 4, static_cast<const char*>(m.pData) + y * m.RowPitch, kThumb * 8);
			device.context()->Unmap(both[k]->texture.Get(), 0);
		}
		if (readable) {
			constexpr float kClose = 1.5f / 255.0f;	 // 動画の読み方の丸めで、これくらいは違う
			bool same = true;
			for (size_t i = 0; i < values[0].size() && same; i++) same = std::abs(half_to_float(values[0][i]) - half_to_float(values[1][i])) <= kClose;
			out.push_back({ w.id, same });
		}
		waiting_.erase(waiting_.begin());
	}
	return out;
}

bool Stamp::make(Device& device, uint64_t id, const Pictures::Picture& p, double scale_x, double scale_y, double blur, double texel, std::wstring& error) {
	const std::array<double, 4> asked = { scale_x, scale_y, blur, texel };
	if (generation_ == device.generation() && id_ == id && made_ == asked) return true;
	made_.reset();
	size_ = {};
	generation_ = device.generation();
	const double width = p.width * std::abs(scale_x), height = p.height * std::abs(scale_y);
	if (width > 0.01 && height > 0.01) {
		// 強くぼかすときは、粗い画素で足りる
		const double fine = std::max(texel, blur / 8.0), pad = blur * 0.5 + fine;
		const auto axis = [&](double size, UINT from) {
			const UINT count = std::clamp(static_cast<UINT>(std::ceil((size + pad * 2.0) / fine - 1e-6)), 1u, 4096u);
			const double pixel = (size + pad * 2.0) / count, k = from / size;  // 書く1画素の px と、1px が読む何画素か
			return Resampler::Axis{ count, static_cast<float>((pixel * 0.5 - pad) * k), static_cast<float>(pixel * k), static_cast<float>(blur * 0.5 * k) };
		};
		const DXGI_FORMAT format = p.channel == Channel::Color ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_R16_FLOAT;
		if (!resampler_.run(device, p.texture.srv.Get(), p.texture.height, std::nullopt, axis(width, p.texture.width), axis(height, p.texture.height), format, texture_, error)) return false;
		size_ = { static_cast<float>(width), static_cast<float>(height), static_cast<float>(width * 0.5 + pad), static_cast<float>(height * 0.5 + pad) };
	}
	id_ = id;
	made_ = asked;
	return true;
}

} // namespace f2d::sim

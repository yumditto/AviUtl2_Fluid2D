#include "sim/fingerprint.h"

#include <algorithm>
#include <cstring>
#include <utility>

#include "shaders/fingerprint_cs.h"

namespace f2d::sim {

namespace {
constexpr UINT kSize = 8;  // 結果の大きさ（バイト）
} // namespace

bool Fingerprint::prepare(Device& device) {
	if (generation_ == device.generation()) return shader_ && sum_view_;
	const Report report = report_;
	*this = Fingerprint{};
	report_ = report;
	generation_ = device.generation();
	std::wstring error;
	if (!device.create_compute(g_fingerprint_cs, sizeof(g_fingerprint_cs), shader_, error)) return false;
	D3D11_BUFFER_DESC d{};
	d.ByteWidth = kSize;
	d.Usage = D3D11_USAGE_DEFAULT;
	d.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
	d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
	D3D11_UNORDERED_ACCESS_VIEW_DESC v{};
	v.Format = DXGI_FORMAT_R32_TYPELESS;
	v.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
	v.Buffer.NumElements = kSize / 4;
	v.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
	return SUCCEEDED(device.device()->CreateBuffer(&d, nullptr, &sum_)) && SUCCEEDED(device.device()->CreateUnorderedAccessView(sum_.Get(), &v, &sum_view_));
}

void Fingerprint::add(Device& device, int frame, const FluidState& state) {
	if (!prepare(device)) return;
	ComPtr<ID3D11Buffer> out;
	if (spare_.empty()) {
		D3D11_BUFFER_DESC d{};
		d.ByteWidth = kSize;
		d.Usage = D3D11_USAGE_STAGING;
		d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		if (FAILED(device.device()->CreateBuffer(&d, nullptr, &out))) return;
	} else {
		out = std::move(spare_.back());
		spare_.pop_back();
	}
	const UINT zero[4] = {};
	device.context()->ClearUnorderedAccessViewUint(sum_view_.Get(), zero);
	run(device, { shader_.Get(), {}, { state.velocity.srv.Get(), state.heat.srv.Get(), state.smoke.srv.Get(), state.tint.srv.Get() }, sum_view_.Get(),
				  groups_of(std::max(state.velocity.width, state.smoke.width)), groups_of(std::max(state.velocity.height, state.smoke.height)) });
	device.context()->CopyResource(out.Get(), sum_.Get());
	waiting_.push_back({ frame, std::move(out) });
}

void Fingerprint::collect(Device& device, bool wait) {
	while (!waiting_.empty()) {
		Waiting& w = waiting_.front();
		D3D11_MAPPED_SUBRESOURCE m{};
		const bool must = wait || waiting_.size() > kWaiting;
		const HRESULT hr = device.context()->Map(w.buffer.Get(), 0, D3D11_MAP_READ, must ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
		if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return;
		if (SUCCEEDED(hr)) {
			uint64_t value = 0;
			std::memcpy(&value, m.pData, sizeof(value));
			device.context()->Unmap(w.buffer.Get(), 0);
			const auto [before, added] = seen_.try_emplace(w.frame, value);
			if (!added) {
				report_.compared++;
				if (before->second != value && report_.different++ == 0) report_.first = w.frame;
			}
			spare_.push_back(std::move(w.buffer));
		}
		waiting_.pop_front();
	}
}

void Fingerprint::drop_from(int frame) {
	std::erase_if(waiting_, [frame](const Waiting& w) { return w.frame >= frame; });
	seen_.erase(seen_.lower_bound(frame), seen_.end());
}

} // namespace f2d::sim

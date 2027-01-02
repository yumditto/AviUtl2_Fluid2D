#include "sim/fingerprint.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#include "shaders/fingerprint_cs.h"
#include "shaders/fingerprint_things_cs.h"

namespace f2d::sim {

bool Fingerprint::prepare(Device& device) {
	if (generation_ == device.generation()) return state_shader_ && things_shader_ && sum_view_;
	Fingerprint fresh;
	fresh.report_ = report_;
	fresh.turn_ = turn_;
	*this = std::move(fresh);
	generation_ = device.generation();
	std::wstring error;
	if (!device.create_compute(g_fingerprint_cs, sizeof(g_fingerprint_cs), state_shader_, error) || !device.create_compute(g_fingerprint_things_cs, sizeof(g_fingerprint_things_cs), things_shader_, error)) return false;
	constexpr UINT size = sizeof(Values::gpu);
	D3D11_BUFFER_DESC d{};
	d.ByteWidth = size;
	d.Usage = D3D11_USAGE_DEFAULT;
	d.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
	d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
	D3D11_UNORDERED_ACCESS_VIEW_DESC v{};
	v.Format = DXGI_FORMAT_R32_TYPELESS;
	v.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
	v.Buffer.NumElements = size / 4;
	v.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
	return SUCCEEDED(device.device()->CreateBuffer(&d, nullptr, &sum_)) && SUCCEEDED(device.device()->CreateUnorderedAccessView(sum_.Get(), &v, &sum_view_));
}

// pass で読む画像の値を、sum_ に足す
void Fingerprint::sum(Device& device, const ComPtr<ID3D11ComputeShader>& shader, Dispatch pass) {
	uint32_t groups[4] = {};
	const auto cover = [&](const auto& views) {
		for (ID3D11ShaderResourceView* view : views) {
			ComPtr<ID3D11Resource> resource;
			ComPtr<ID3D11Texture2D> texture;
			if (view) view->GetResource(&resource);
			if (!resource || FAILED(resource.As(&texture))) continue;
			D3D11_TEXTURE2D_DESC d{};
			texture->GetDesc(&d);
			groups[0] = std::max(groups[0], groups_of(d.Width));
			groups[1] = std::max(groups[1], groups_of(d.Height));
		}
	};
	cover(pass.inputs);
	cover(pass.pictures);
	cover(pass.shapes);
	ComPtr<ID3D11Buffer> constants;
	std::wstring error;
	if (groups[0] == 0 || !device.create_constants(groups, sizeof(groups), constants, error)) return;
	pass.shader = shader.Get();
	pass.constants[2] = constants.Get();
	pass.output = sum_view_.Get();
	pass.groups_x = groups[0];
	pass.groups_y = groups[1];
	run(device, pass);
}

void Fingerprint::add(Device& device, int frame, const FluidState& state, const Solver* solver) {
	if (!prepare(device)) return;
	Waiting w{ frame, nullptr, {} };
	if (spare_.empty()) {
		D3D11_BUFFER_DESC d{};
		d.ByteWidth = sizeof(Values::gpu);
		d.Usage = D3D11_USAGE_STAGING;
		d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
		if (FAILED(device.device()->CreateBuffer(&d, nullptr, &w.buffer))) return;
	} else {
		w.buffer = std::move(spare_.back());
		spare_.pop_back();
	}
	w.values.turn = ++turn_;
	const UINT zero[4] = {};
	device.context()->ClearUnorderedAccessViewUint(sum_view_.Get(), zero);
	Dispatch pass;
	pass.inputs = { state.velocity.srv.Get(), state.heat.srv.Get(), state.smoke.srv.Get(), state.tint.srv.Get() };
	if (state.warp.srv) pass.inputs = { state.velocity.srv.Get(), nullptr, state.warp.srv.Get() };
	sum(device, state_shader_, pass);
	if (solver) {
		Dispatch things;
		solver->add_things(things);
		sum(device, things_shader_, things);
		w.values.things = solver->values();
	}
	device.context()->CopyResource(w.buffer.Get(), sum_.Get());
	waiting_.push_back(std::move(w));
}

void Fingerprint::compare(int frame, const Values& values) {
	const auto [seen, added] = seen_.try_emplace(frame, values);
	if (added) return;
	const Values& before = seen->second;
	report_.compared++;
	Difference d;
	d.frame = frame;
	d.before = before.turn;
	d.now = values.turn;
	for (int part = 0; part < kAmount; part++)
		for (int i = 0; i < kAcross * kAcross; i++) {
			const size_t k = static_cast<size_t>(part * kAcross * kAcross + i);
			if (before.gpu[k] == values.gpu[k]) continue;
			if (part < kOpen && d.places[kVelocity] + d.places[kHeat] + d.places[kSmoke] == 0) {
				d.x = i % kAcross;
				d.y = i / kAcross;
			}
			d.places[static_cast<size_t>(part)]++;
		}
	if (d.places[kVelocity] + d.places[kHeat] + d.places[kSmoke] == 0) {
		wrong_.erase(frame);
		return;
	}
	d.values = before.things != values.things;
	for (size_t i = 0; i < kAcross * kAcross; i++) {
		const size_t k = static_cast<size_t>(kAmount) * kAcross * kAcross + i;
		d.amount = std::max(d.amount, std::abs(static_cast<int32_t>(values.gpu[k] - before.gpu[k])) / kAmountOne);
	}
	report_.most = std::max(report_.most, d.amount);
	if (report_.different++ == 0) report_.first = frame;
	wrong_.insert(frame);
	if (!wrong_.count(frame - 1)) differences_.push_back(d);
}

void Fingerprint::collect(Device& device, bool wait) {
	while (!waiting_.empty()) {
		Waiting& w = waiting_.front();
		D3D11_MAPPED_SUBRESOURCE m{};
		const bool must = wait || waiting_.size() > kWaiting;
		const HRESULT hr = device.context()->Map(w.buffer.Get(), 0, D3D11_MAP_READ, must ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &m);
		if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return;
		if (SUCCEEDED(hr)) {
			std::memcpy(w.values.gpu.data(), m.pData, sizeof(Values::gpu));
			device.context()->Unmap(w.buffer.Get(), 0);
			compare(w.frame, w.values);
			spare_.push_back(std::move(w.buffer));
		}
		waiting_.pop_front();
	}
}

void Fingerprint::drop_from(int frame) {
	std::erase_if(waiting_, [frame](const Waiting& w) { return w.frame >= frame; });
	seen_.erase(seen_.lower_bound(frame), seen_.end());
	wrong_.erase(wrong_.lower_bound(frame), wrong_.end());
}

} // namespace f2d::sim

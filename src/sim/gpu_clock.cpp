#include "sim/gpu_clock.h"

#include <thread>

namespace f2d::sim {

namespace {

ComPtr<ID3D11Query> create_query(Device& device, D3D11_QUERY type) {
	const D3D11_QUERY_DESC d{ type, 0 };
	ComPtr<ID3D11Query> q;
	device.device()->CreateQuery(&d, &q);  // 作れなければ、待たない・測らないだけで続ける
	return q;
}

} // namespace

void Pacer::submit(Device& device) {
	ID3D11DeviceContext* context = device.context();
	if (const auto q = create_query(device, D3D11_QUERY_EVENT)) {
		context->End(q.Get());
		waiting_.push_back(q);
	}
	context->Flush();
	while (waiting_.size() > kAhead) {
		// デバイスが失われたときは S_FALSE 以外が返るので、止まらない
		while (context->GetData(waiting_.front().Get(), nullptr, 0, 0) == S_FALSE) std::this_thread::yield();
		waiting_.pop_front();
	}
}

void GpuClock::begin(Device& device) {
	Span& s = spans_[next_];
	open_ = false;
	if (s.busy) return;	 // まだ結果が来ていない。この回は測らない
	if (!s.stop) {
		s.disjoint = create_query(device, D3D11_QUERY_TIMESTAMP_DISJOINT);
		s.start = create_query(device, D3D11_QUERY_TIMESTAMP);
		s.stop = create_query(device, D3D11_QUERY_TIMESTAMP);
		if (!s.disjoint || !s.start || !s.stop) return;
	}
	device.context()->Begin(s.disjoint.Get());
	device.context()->End(s.start.Get());
	open_ = true;
}

void GpuClock::end(Device& device) {
	if (!open_) return;
	open_ = false;
	Span& s = spans_[next_];
	device.context()->End(s.stop.Get());
	device.context()->End(s.disjoint.Get());
	s.busy = true;
	next_ = (next_ + 1) % spans_.size();
}

bool GpuClock::take(Device& device, double& ms) {
	ID3D11DeviceContext* context = device.context();
	while (spans_[oldest_].busy) {
		Span& s = spans_[oldest_];
		D3D11_QUERY_DATA_TIMESTAMP_DISJOINT rate{};
		UINT64 start = 0, stop = 0;
		const auto read = [&](ID3D11Query* q, void* data, UINT size) { return context->GetData(q, data, size, D3D11_ASYNC_GETDATA_DONOTFLUSH); };
		const HRESULT hr = read(s.disjoint.Get(), &rate, sizeof(rate));
		if (hr == S_FALSE) return false;
		const bool ok = hr == S_OK && read(s.start.Get(), &start, sizeof(start)) == S_OK && read(s.stop.Get(), &stop, sizeof(stop)) == S_OK;
		s.busy = false;
		oldest_ = (oldest_ + 1) % spans_.size();
		if (!ok || rate.Disjoint || rate.Frequency == 0) continue;	// 途中でGPUの速さが変わった回は捨てる
		ms = static_cast<double>(stop - start) * 1000.0 / static_cast<double>(rate.Frequency);
		return true;
	}
	return false;
}

} // namespace f2d::sim

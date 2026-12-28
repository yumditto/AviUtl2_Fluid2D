#include "sim/state_check.h"

#include <iterator>

namespace f2d::sim {

void StateSnapshot::capture(ID3D11DeviceContext* c) {
	entries_.clear();
	auto add = [&](const wchar_t* name, const void* data, size_t size) {
		const auto* p = static_cast<const unsigned char*>(data);
		entries_.push_back({ name, { p, p + size } });
	};
	// 取り出した物は参照が増えるので、番地だけ控えて放す
	auto add_objects = [&](const wchar_t* name, auto** objects, size_t count) {
		add(name, objects, sizeof(*objects) * count);
		for (size_t i = 0; i < count; i++)
			if (objects[i]) objects[i]->Release();
	};

	ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
	ID3D11DepthStencilView* dsv[1] = {};
	c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtv, dsv);
	add_objects(L"描画先", rtv, std::size(rtv));
	add_objects(L"深度", dsv, 1);
	ID3D11BlendState* blend[1] = {};
	float factor[4] = {};
	UINT mask = 0;
	c->OMGetBlendState(blend, factor, &mask);
	add_objects(L"合成", blend, 1);
	add(L"合成の係数", factor, sizeof(factor));
	add(L"合成のマスク", &mask, sizeof(mask));
	ID3D11DepthStencilState* depth[1] = {};
	UINT ref = 0;
	c->OMGetDepthStencilState(depth, &ref);
	add_objects(L"深度の設定", depth, 1);

	UINT n = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
	D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE] = {};
	c->RSGetViewports(&n, viewports);
	add(L"表示の範囲の数", &n, sizeof(n));
	add(L"表示の範囲", viewports, sizeof(viewports));
	ID3D11RasterizerState* raster[1] = {};
	c->RSGetState(raster);
	add_objects(L"ラスタライザ", raster, 1);

	ID3D11InputLayout* layout[1] = {};
	c->IAGetInputLayout(layout);
	add_objects(L"頂点の形", layout, 1);
	D3D11_PRIMITIVE_TOPOLOGY topology{};
	c->IAGetPrimitiveTopology(&topology);
	add(L"図形の種類", &topology, sizeof(topology));
	ID3D11Buffer* vertex[1] = {};
	UINT stride = 0, offset = 0;
	c->IAGetVertexBuffers(0, 1, vertex, &stride, &offset);
	add_objects(L"頂点バッファ", vertex, 1);
	ID3D11Buffer* index[1] = {};
	DXGI_FORMAT index_format{};
	UINT index_offset = 0;
	c->IAGetIndexBuffer(index, &index_format, &index_offset);
	add_objects(L"番号バッファ", index, 1);

	ID3D11VertexShader* vs[1] = {};
	c->VSGetShader(vs, nullptr, nullptr);
	add_objects(L"頂点シェーダー", vs, 1);
	ID3D11PixelShader* ps[1] = {};
	c->PSGetShader(ps, nullptr, nullptr);
	add_objects(L"ピクセルシェーダー", ps, 1);
	ID3D11ComputeShader* cs[1] = {};
	c->CSGetShader(cs, nullptr, nullptr);
	add_objects(L"計算シェーダー", cs, 1);

	constexpr UINT kSlots = 8;
	ID3D11Buffer* buffers[kSlots] = {};
	c->VSGetConstantBuffers(0, kSlots, buffers);
	add_objects(L"頂点の定数", buffers, kSlots);
	c->PSGetConstantBuffers(0, kSlots, buffers);
	add_objects(L"ピクセルの定数", buffers, kSlots);
	c->CSGetConstantBuffers(0, kSlots, buffers);
	add_objects(L"計算の定数", buffers, kSlots);
	ID3D11ShaderResourceView* views[kSlots] = {};
	c->PSGetShaderResources(0, kSlots, views);
	add_objects(L"ピクセルの画像", views, kSlots);
	c->CSGetShaderResources(0, kSlots, views);
	add_objects(L"計算の画像", views, kSlots);
	ID3D11UnorderedAccessView* uavs[kSlots] = {};
	c->CSGetUnorderedAccessViews(0, kSlots, uavs);
	add_objects(L"計算の書き込み先", uavs, kSlots);
	ID3D11SamplerState* samplers[kSlots] = {};
	c->PSGetSamplers(0, kSlots, samplers);
	add_objects(L"ピクセルのサンプラー", samplers, kSlots);
}

std::wstring StateSnapshot::diff(const StateSnapshot& after) const {
	std::wstring out;
	for (size_t i = 0; i < entries_.size() && i < after.entries_.size(); i++) {
		if (entries_[i].bytes == after.entries_[i].bytes) continue;
		if (!out.empty()) out += L"、";
		out += entries_[i].name;
	}
	return out;
}

} // namespace f2d::sim

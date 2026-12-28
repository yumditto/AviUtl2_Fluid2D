// 本体のD3D11デバイスで計算するための入れ物。AviUtl2 には依存しない
// - 本体の描画の状態は SwapDeviceContextState で丸ごと退避・復元する（StateScope）
// - 使う側は、全体で1つの鍵を掛けてから呼ぶ（命令の列は1つしかないため）
#pragma once
#include <d3d11_1.h>
#include <wrl/client.h>

#include <string>

namespace f2d::sim {

using Microsoft::WRL::ComPtr;

// "名前 0x80070057" の形
std::wstring hr_text(const wchar_t* what, HRESULT hr);

class Device {
public:
	// このデバイスで使えるようにする。前と違うデバイスなら作り直す（世代が増える）。使えなければ false
	bool attach(ID3D11Device* device, std::wstring& error);
	ID3D11Device* device() const { return device_.Get(); }
	ID3D11DeviceContext* context() const { return context_.Get(); }
	// デバイスが変わるたびに増える。自前の物が古いデバイスの物かを見る
	int generation() const { return generation_; }
	// 使えなくなった理由（使えていれば S_OK）
	HRESULT removed_reason() const { return device_ ? device_->GetDeviceRemovedReason() : S_OK; }
	void reset();

	bool create_compute(const void* code, size_t size, ComPtr<ID3D11ComputeShader>& out, std::wstring& error) const;
	// 計算で読み書きするテクスチャ（UAV と SRV）
	struct Texture {
		ComPtr<ID3D11Texture2D> texture;
		ComPtr<ID3D11ShaderResourceView> srv;
		ComPtr<ID3D11UnorderedAccessView> uav;
		UINT width = 0, height = 0;
		DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
	};
	bool create_texture(UINT width, UINT height, DXGI_FORMAT format, Texture& out, std::wstring& error) const;

private:
	friend class StateScope;
	ComPtr<ID3D11Device> device_;
	ComPtr<ID3D11DeviceContext> context_;
	ComPtr<ID3D11DeviceContext1> context1_;
	ComPtr<ID3DDeviceContextState> state_;	// 自前の状態
	int generation_ = 0;
};

// 作ってから消えるまで、自前の状態で動かす。消えるときに本体の状態へ戻す
class StateScope {
public:
	explicit StateScope(Device& device);
	~StateScope();
	StateScope(const StateScope&) = delete;
	StateScope& operator=(const StateScope&) = delete;

private:
	Device& device_;
	ComPtr<ID3DDeviceContextState> host_;
};

// 定数（b0）つきで計算シェーダーを1回動かす。StateScope の中で呼ぶ
struct Dispatch {
	ID3D11ComputeShader* shader = nullptr;
	const void* constants = nullptr;
	UINT constants_size = 0;  // 16の倍数
	ID3D11UnorderedAccessView* uav = nullptr;
	UINT groups_x = 1, groups_y = 1;
};
bool run(Device& device, const Dispatch& dispatch, std::wstring& error);

} // namespace f2d::sim

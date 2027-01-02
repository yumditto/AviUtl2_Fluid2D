// 本体のD3D11デバイスで計算するための入れ物。AviUtl2 には依存しない
// - 本体の描画の状態は SwapDeviceContextState で丸ごと退避・復元する（StateScope）
// - 使う側は、全体で1つの鍵を掛けてから呼ぶ（命令の列は1つしかないため）
#pragma once
#include <d3d11_1.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <array>
#include <limits>
#include <optional>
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
	// Windowsが知らせる、このプログラムがあとどれだけ使えるか（バイト）。分からなければ無限大
	struct Free {
		double vram = std::numeric_limits<double>::infinity(), memory = std::numeric_limits<double>::infinity();
	};
	Free free() const;
	void pretend_free(std::optional<Free> free) { pretended_ = free; }	// テスト用：空きをこの量に見せる
	// 使えなくなった理由（使えていれば S_OK）
	HRESULT removed_reason() const { return device_ ? device_->GetDeviceRemovedReason() : S_OK; }
	void reset();

	bool create_compute(const void* code, size_t size, ComPtr<ID3D11ComputeShader>& out, std::wstring& error) const;
	// テクスチャの置き場所。メインメモリの物は、GPUの命令で写すだけで、計算には使えない（srv と uav がない）
	enum class Place { Vram, Memory };
	// 計算で読み書きするテクスチャ（UAV と SRV）
	struct Texture {
		ComPtr<ID3D11Texture2D> texture;
		ComPtr<ID3D11ShaderResourceView> srv;
		ComPtr<ID3D11UnorderedAccessView> uav;
		UINT width = 0, height = 0;
		DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;
	};
	bool create_texture(UINT width, UINT height, DXGI_FORMAT format, Texture& out, std::wstring& error, Place place = Place::Vram) const;
	// テスト用：あと何枚作れることにするか（マイナスなら制限なし）
	void limit_textures(int count) { textures_left_ = count; }
	// シェーダーに渡す、あとから変えない定数。size は16の倍数
	bool create_constants(const void* data, UINT size, ComPtr<ID3D11Buffer>& out, std::wstring& error) const;

private:
	friend class StateScope;
	ComPtr<ID3D11Device> device_;
	ComPtr<ID3D11DeviceContext> context_;
	ComPtr<ID3D11DeviceContext1> context1_;
	ComPtr<ID3DDeviceContextState> state_;	// 自前の状態
	ComPtr<IDXGIAdapter3> adapter_;
	std::optional<Free> pretended_;
	int generation_ = 0;
	mutable int textures_left_ = -1;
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

// 計算シェーダーを1回動かす。StateScope の中で呼ぶ。終わると、使った画像を外す
struct Dispatch {
	ID3D11ComputeShader* shader = nullptr;
	std::array<ID3D11Buffer*, 5> constants{};			  // b0〜b4
	std::array<ID3D11ShaderResourceView*, 4> inputs{};	  // t0〜t3
	ID3D11UnorderedAccessView* output = nullptr;		  // u0
	UINT groups_x = 1, groups_y = 1;
	std::array<ID3D11ShaderResourceView*, 4> pictures{};  // t4〜t7。発生源1〜4の絵
	ID3D11UnorderedAccessView* output2 = nullptr;		  // u1
	std::array<ID3D11ShaderResourceView*, 4> shapes{};	  // t8〜t11。障害物1〜4の形
	ID3D11ShaderResourceView* eddies = nullptr;			  // t12。渦と乱流の模様か、なめらかにした流速
};
void run(Device& device, const Dispatch& dispatch);

// シェーダーの numthreads(8, 8, 1) で、画素の数を覆う組の数
constexpr UINT groups_of(UINT pixels) { return (pixels + 7) / 8; }

} // namespace f2d::sim

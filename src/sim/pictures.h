// 発生源にする、別のレイヤーの絵。中身で決まる番号で出し入れする
// 計算し直すときに要るので、メインメモリに控えを残す（VRAMには、最近使った物だけ）
#pragma once
#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <vector>

#include "core/params.h"
#include "sim/device.h"

namespace f2d::sim {

// 絵の大きさを変えながら、ぼかす
class Resampler {
public:
	struct Axis {
		UINT count;			   // 書く画像の大きさ
		float start = 0.5f;	   // 書く画像の最初の画素の真ん中が、読む画像の端から何画素目か
		float pitch = 1.0f;	   // 書く画像の1画素が、読む画像の何画素分か
		float blur = 0.0f;	   // ぼかす幅の半分（読む画像の画素の数）
	};
	// from の channel の値を、横・縦の順に写す。out は大きさが違えば作り直す
	// channel がなければ、4つの数をそのまま写す
	bool run(Device& device, ID3D11ShaderResourceView* from, UINT from_height, std::optional<Channel> channel, const Axis& x, const Axis& y, DXGI_FORMAT format, Device::Texture& out,
			 std::wstring& error);

private:
	ComPtr<ID3D11ComputeShader> shader_;
	Device::Texture across_;  // 横だけ済んだ物
	int generation_ = 0;
};

class Pictures {
public:
	struct Picture {
		Device::Texture texture;  // アルファか輝度なら1つの数、色なら乗算済みアルファの4つの数
		float width = 0.0f, height = 0.0f;	// 元の絵の大きさ（オブジェクトの px）
		Channel channel = Channel::Alpha;
	};

	// 絵を写して残す。shrink は、何px を1画素にするか（1以上）
	// 上限を超えたら、drop_first の小さい順に捨てる。捨ててもまた作れる物は、マイナスにする
	bool add(Device& device, uint64_t id, ID3D11Texture2D* image, Channel channel, double shrink, int drop_first, std::wstring& error);
	bool has(uint64_t id) const { return entries_.count(id) != 0; }
	// あれば、最後に使った kKeep 個のうちは捨てない（上限を超えても）
	static constexpr int kKeep = 8;
	bool keep(uint64_t id);
	// VRAMに用意して返す。なければ nullptr
	const Picture* find(Device& device, uint64_t id);
	void erase(uint64_t id) { entries_.erase(id); }
	void clear() { entries_.clear(); }
	void set_limit(double bytes) { limit_ = bytes; }
	double bytes() const;
	size_t count() const { return entries_.size(); }

	// image と、残してある id の絵が違わないかを調べ始める。答えは、何フレームかあとに collect で受け取る
	void compare(Device& device, uint64_t id, ID3D11Texture2D* image);
	struct Compared {
		uint64_t id;
		bool same;
	};
	std::vector<Compared> collect(Device& device, bool wait = false);

private:
	static constexpr UINT kThumb = 16;	 // 見比べるための、小さい絵の大きさ
	static constexpr size_t kInVram = 12, kWaiting = 16;
	struct Entry {
		Picture picture;		 // texture は、VRAMにないときは空
		Device::Texture memory, thumb;
		int drop_first = 0;
		long long used = 0;
	};
	struct Waiting {
		uint64_t id;
		Device::Texture held, seen;	 // メインメモリの、小さい絵
	};
	void ready(Device& device);
	bool shrink_to_thumb(Device& device, ID3D11Texture2D* image, Channel channel, Device::Texture& out);
	void trim();

	int generation_ = 0;
	std::map<uint64_t, Entry> entries_;
	std::vector<Waiting> waiting_;
	Resampler resampler_;
	Device::Texture small_;
	double limit_ = 1e9;
	long long clock_ = 0;
};

// 発生源の絵を、画面での大きさと「ぼかし」に合わせて作り直した物。同じ値なら作り直さない
class Stamp {
public:
	// texel は、画面の何px を1画素にするか。scale は拡大率
	bool make(Device& device, uint64_t id, const Pictures::Picture& picture, double scale_x, double scale_y, double blur, double texel, std::wstring& error);
	ID3D11ShaderResourceView* view() const { return texture_.srv.Get(); }
	struct Size {
		float width = 0.0f, height = 0.0f, half_x = 0.0f, half_y = 0.0f;
	};
	const Size& size() const { return size_; }

private:
	std::optional<std::array<double, 4>> made_;	 // 今の texture_ を作った値
	uint64_t id_ = 0;
	int generation_ = 0;
	Resampler resampler_;
	Device::Texture texture_;
	Size size_;
};

} // namespace f2d::sim

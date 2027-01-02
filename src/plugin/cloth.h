// 「流体化」を掛けた絵：全部のフレームの置き方と、形（docs/01 の4.3）
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "core/params.h"
#include "layers.h"
#include "sdk.h"

namespace f2d {

// 本体の関数を呼ぶので、gpu().mutex を持たないで使う
class Cloth {
public:
	// 描くたびに、始めに呼ぶ。image は、今のフレームの絵。位置を読めなければ false
	bool read(FILTER_PROC_VIDEO& video, Layers& layers, ID3D11Texture2D* image);
	// 前に呼んだときから、fill の結果が変わったら増える
	long long revision() const { return revision_; }
	// 全部のフレームの、絵の置き方と形の番号を入れる
	void fill(std::vector<FrameParams>& frames) const;
	// 今のフレームで、絵が画面に見えている所（前に掛かった効果が動かした分も入る）
	const Pose& seen() const { return seen_; }
	// 画面と同じ大きさにした絵が、画面にぴったり重なるように、オブジェクトの位置・拡大率・角度を打ち消す
	void cancel(OBJECT_IMAGE_PARAM& param) const;

private:
	bool steady(const FILTER_PROC_VIDEO& video, uint64_t& key);
	Pose pose_at(const FILTER_PROC_VIDEO& video, double offset) const;
	void read_poses(const FILTER_PROC_VIDEO& video);

	std::vector<Pose> poses_;
	OBJECT_IMAGE_PARAM out_{}, moved_{};  // オブジェクトの位置など（今のフレーム）と、前に掛かった効果が動かした分
	bool whole_ = false;				  // フィルタオブジェクト（画面全体の絵）か
	bool adds_ = false;					  // poses_ に moved_ を入れるか。変わらない絵なら、どのフレームでも同じなので入れられる
	Pose seen_;
	uint64_t picture_ = 0;	// 形の番号。0なら、画面全体に絵があるとみなす
	std::string text_;		// 前に見たときの、オブジェクトの設定
	uint64_t key_ = 0;		// そのときの、絵の中身に効く設定から決まる番号。0なら、変わる絵
	long long revision_ = 0;
	bool warned_pose_ = false, told_ = false;
};

} // namespace f2d

// 「流体化」を掛けた絵：計算する範囲、全部のフレームの置き方、形（docs/01 の4.3）
#pragma once
#include <cstdint>
#include <map>
#include <string>
#include <vector>

#include "core/params.h"
#include "items.h"
#include "layers.h"
#include "sdk.h"

namespace f2d {

// 本体の関数を呼ぶので、gpu().mutex を持たないで使う
class Cloth {
public:
	// 描くたびに、始めに呼ぶ。image は、今のフレームの絵。位置を読めなければ false
	bool read(FILTER_PROC_VIDEO& video, const ui::FluidizeItems& ui, Layers& layers, ID3D11Texture2D* image);
	// 前に呼んだときから、fill の結果が変わったら増える
	long long revision() const { return revision_; }
	// 全部のフレームの、絵の置き方と形の番号を入れる。別のレイヤーの位置は、先に入れておく
	void fill(std::vector<FrameParams>& frames) const;

	// 「絵のまわり」だけを計算するか。でなければ、画面全体
	bool around() const { return around_; }
	// 計算する範囲の大きさと、出す絵の大きさ（px）
	struct Size {
		int width = 0, height = 0;
	};
	Size area() const { return area_; }
	Size output() const { return output_; }
	// 「絵のまわり」で、端から、だんだん透明にする幅（px）。元の絵には掛からない
	double edge() const { return edge_; }
	// 今のフレームで、出す絵のどこに、元の絵があるか（前に掛かった効果が動かした分も入る）
	const Pose& seen() const { return seen_; }
	// 画面全体なら、画面と同じ大きさにした絵が画面にぴったり重なるように、オブジェクトの位置・拡大率・角度を打ち消す
	void cancel(OBJECT_IMAGE_PARAM& param) const;

	// 「絵を出し続ける」か。そのときの、過去の絵の作り方
	bool emits() const { return emits_; }
	const OwnPicture& own() const { return own_; }

private:
	void read_settings(const FILTER_PROC_VIDEO& video);
	void read_places(const FILTER_PROC_VIDEO& video);
	void choose_area(const FILTER_PROC_VIDEO& video, const ui::FluidizeItems& ui, int width, int height);
	void read_own(const FILTER_PROC_VIDEO& video, ID3D11Texture2D* image);
	Pose pose_at(size_t frame) const;

	std::vector<OBJECT_IMAGE_PARAM> places_;  // 全部のフレームの、オブジェクトの位置など
	OBJECT_IMAGE_PARAM out_{}, moved_{};	  // 今のフレームの位置などと、前に掛かった効果が動かした分
	std::map<int, OBJECT_IMAGE_PARAM> moves_;  // 変わる絵で「絵を出し続ける」とき：描いたフレーム → そのときの moved_
	bool whole_ = false;   // フィルタオブジェクト（画面全体の絵）か
	bool flat_ = true;	   // どのフレームでも、X軸・Y軸の回転とZがないか
	bool around_ = false, emits_ = false;
	bool adds_ = false;	 // 全部のフレームに moved_ を入れるか。変わらない絵なら、どのフレームでも同じなので入れられる
	Size area_, output_;
	double edge_ = 0.0;
	Pose seen_;
	uint64_t picture_ = 0;	// 形の番号。0なら、計算する範囲の全体に絵があるとみなす
	int number_ = 0;		// 個別オブジェクトの番号
	std::string text_;		// 前に見たときの、オブジェクトの設定
	OwnPicture own_;		// その設定から決まる分は、いつも入っている
	long long revision_ = 0;
	std::wstring told_area_;  // ログに出した、「絵のまわり」にした理由
	bool told_changes_ = false;
};

} // namespace f2d

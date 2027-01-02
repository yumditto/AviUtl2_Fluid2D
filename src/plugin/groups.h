// グループ制御の動き。get_output_image_param には入っていないので、こちらで重ねる（docs/05 #20）
#pragma once
#include <string>
#include <vector>

#include "core/placement.h"
#include "sdk.h"

namespace f2d {

class Groups {
public:
	// 描くたびに、始めに呼ぶ。「流体」と時間の重なるグループ制御を、レイヤー layers より上から探す
	// all でないときは、前に見つけた物のほかは、レイヤー1つずつ見直す
	void read(const FILTER_PROC_VIDEO& video, int layers, bool all);
	// 動きに効く設定が変わったら増える
	int version() const { return version_; }
	// layer の物が、frame（「流体」の始まりを0とする）に受ける動き。「流体」も一緒に動かす分は除く
	// joins は、その物がグループ制御の対象になるか
	Placement at(const EDIT_SECTION& edit, int layer, bool joins, int frame) const;

private:
	struct Group {
		int layer = 0, start = 0, end = 0;	// フレームは「流体」の始まりを0とする
		int reach = 0;						// 対象レイヤー数。0なら、下の全部
		bool joins = true;					// 上のグループ制御の対象になるか
		bool enabled = true;
		EFFECT_HANDLE effect = nullptr;	 // 今回の描画の間だけ使える
		std::string text;  // 設定の全部
	};
	bool read_group(const FILTER_PROC_VIDEO& video, OBJECT_HANDLE object, Group& out);
	void scan(const FILTER_PROC_VIDEO& video, int layer);
	std::vector<const Group*> above(int layer, bool joins, int frame) const;
	Placement read_pose(const EDIT_SECTION& edit, const Group& group, int frame) const;
	static void warn(bool& told, const std::wstring& text);

	std::vector<Group> groups_;	 // レイヤーの順
	std::string text_;
	int version_ = 0, layers_ = 0, next_ = 0;
	int origin_ = 0, count_ = 0;  // 「流体」の始まりの、シーンのフレーム番号と、長さ
	int own_layer_ = 0;			  // 「流体」のレイヤーと、グループ制御の対象になるか
	bool own_joins_ = false;
	bool told_items_ = false, told_effects_ = false, told_depth_ = false, told_own_ = false;  // 同じことを何度もログに出さない
};

} // namespace f2d

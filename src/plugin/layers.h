// 発生源や障害物にする、別のレイヤーの物：過去の位置と絵を用意する（docs/01 の3.6）
#pragma once
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "core/past.h"
#include "core/record.h"
#include "groups.h"
#include "sdk.h"
#include "sim/pictures.h"

namespace f2d {

// 「流体化」を掛けた絵そのもの。「絵を出し続ける」で、レイヤーの絵と同じように、過去の絵を用意する
struct OwnPicture {
	ID3D11Texture2D* image = nullptr;  // 今のフレームの絵
	int64_t id = 0;					   // どの物か
	OBJECT_HANDLE handle = nullptr;	   // その設定。今回の描画の間だけ使える
	std::string content;			   // 絵の中身に効く設定
	Alias alias;					   // 「流体化」より前の効果だけ
	PastPlan plan;
	std::vector<Pose> poses;  // 全部のフレームの、絵の置き方
	bool quiet = false;		  // ログに出さないか
};

// 本体の関数を呼ぶので、書いてある物のほかは、gpu().mutex を持たないで呼ぶ
class Layers {
public:
	// 発生源か障害物の、相手のレイヤー（どちらも0からの番号）と、使う値
	static constexpr int kOwn = -1;	 // レイヤーの番号の代わりに、「流体化」を掛けた絵そのもの
	struct Use {
		int index = 0, layer = 0;
		Channel channel = Channel::Alpha;
		double fine = 1.0;		// 絵に要る細かさ（画面の px）
		bool obstacle = false;	// index は、障害物の番号

		bool operator==(const Use&) const = default;
	};

	// 描くたびに、始めに呼ぶ。相手の設定・位置と、今のフレームの絵を読む。own は、uses に kOwn があるときだけ見る
	void read(FILTER_PROC_VIDEO& video, const std::vector<Use>& uses, bool saving, const OwnPicture& own = {});
	// 前に呼んだときから、fill の結果が変わったら増える
	long long revision() const { return revision_; }
	// 発生源と障害物の、全部のフレームの位置と絵の番号を入れる。frames の数は、オブジェクトの長さ
	void fill(std::vector<FrameParams>& frames) const;
	// from から last までの、まだない絵を作り直す（いくつか作ったら戻る）。作り直せない絵は、ないことにする（revision が増える）
	// from の絵がなく、どうしても作れないときは false
	bool prepare(FILTER_PROC_VIDEO& video, const Record& record, int from, int last);

	// 「流体化」を掛けた、変わらないはずの絵を、id の番号で残す。もうあれば、今の絵と見比べる。見比べて違っていたら false
	bool keep_own(uint64_t id, ID3D11Texture2D* image);

	// 記録した絵。gpu().mutex を持って使う
	sim::Pictures pictures;

private:
	// レイヤーの上の1つの物。フレームは、「流体」の始まりを0とした番号
	struct Body {
		int64_t id = 0;
		int layer = 0, start = 0, end = 0;
		OBJECT_HANDLE handle = nullptr;	 // 今回の描画の間だけ使える
		std::string content, placing;	 // 絵の中身に効く設定と、それも入れた全部の設定
		uint64_t key = 0;				 // content から決まる番号
		uint64_t copy = 0;				 // Still：何回目に写した絵か（next_copy）
		Alias alias;
		PastPlan plan;
		int checks = 0, checked = -1;	// 作り直した絵が本物と同じだった回数と、最後に確かめたフレーム
		int shift = 0;					// 動画の時刻の、丸めのずらし方（kShifts の番号）
		bool joins = true;		// グループ制御の対象になるか
		int grouped = 0;		// poses を読んだときの、グループ制御の番号（Groups::version）
		int first = 0;			// poses と values の最初のフレーム
		std::vector<Pose> poses;
		std::vector<uint64_t> values;	// Remake：そのフレームの設定の値から決まる番号
		std::map<int, uint64_t> recorded;	// Record：絵を残したフレーム → 何回目に写した絵か（next_copy）
		std::set<uint64_t> owned;		// 残した絵の番号（Remake の物は、いつでも作れるので入れない）
		int replaced = 0;				// 残した絵が、あとで違う絵になった数

		bool covers(int frame) const { return frame >= start && frame <= end; }
		uint64_t picture(int frame, const Use& use) const;	// 絵の番号。0なら、絵がない
		double shrink(int frame, const Use& use) const;		// 絵を残すときに、何画素を1つにまとめるか
	};
	struct Layer {
		std::vector<Body> bodies;
		size_t next = 0;  // 次に設定を見直す物
		bool unreadable = false;
	};
	struct Now {  // 今回の描画の値
		int frame = 0, count = 1;
		double seconds = 1.0;  // 1フレームの長さ
		int origin = 0;		   // 「流体」の始まりの、シーンのフレーム番号
	};

	void read_bodies(FILTER_PROC_VIDEO& video, int number, Layer& layer, bool all);
	void read_settings(FILTER_PROC_VIDEO& video, int number, Body& body);
	void read_own(const FILTER_PROC_VIDEO& video, Body& body, const OwnPicture& own);
	void take_content(int number, Body& body, std::string content, Alias alias, PastPlan plan);
	Pose read_pose(const FILTER_PROC_VIDEO& video, const Body& body, int frame);
	void read_poses(const FILTER_PROC_VIDEO& video, Body& body, bool all);
	uint64_t read_values(const FILTER_PROC_VIDEO& video, const Body& body, int frame) const;
	void read_all_values(const FILTER_PROC_VIDEO& video, Body& body);
	ID3D11Texture2D* read_picture(FILTER_PROC_VIDEO& video, int number, Layer& layer) const;
	void take_now(FILTER_PROC_VIDEO& video, int number, Body& body, ID3D11Texture2D* real);
	void verify(FILTER_PROC_VIDEO& video, int number, Body& body, ID3D11Texture2D* real, const Use& use);
	bool next_shift(int number, Body& body);
	bool make(FILTER_PROC_VIDEO& video, Body& body, int frame, const Use& use);
	bool keep(Body& body, int frame, const Use& use, ID3D11Texture2D* image);
	bool lost(const Body& body, int frame, const Use& use) const;
	void renew(Body& body, int frame);
	void drop_pictures(Body& body);
	void use_record(int number, Body& body, const std::string& why);
	ID3D11Texture2D* remake(FILTER_PROC_VIDEO& video, const Body& body, int frame);
	bool upload_video(FILTER_PROC_VIDEO& video, const Body& body, const AliasEffect& effect, int frame);
	void collect();
	std::wstring name_of(int number) const;

	std::vector<Use> uses_;
	std::map<int, Layer> layers_;  // 0からのレイヤーの番号 → その上の物
	Groups groups_;
	Now now_;
	long long revision_ = 0;
	bool saving_ = false, warned_pose_ = false;
	bool quiet_ = false;  // OwnPicture の quiet
	uint64_t own_ = 0;			// keep_own の番号
	bool own_changes_ = false;	// それが、見比べて違っていたか
};

// エフェクトの種類。設定の文字列と、並び順が合わなければ空
std::vector<EffectKind> read_kinds(EDIT_SECTION& edit, OBJECT_HANDLE object, const Alias& alias);

} // namespace f2d

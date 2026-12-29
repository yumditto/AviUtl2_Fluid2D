// どのフレームの状態を、VRAMとメモリのどちらに残すかを決める棚。状態（State）の中身は見ない
// - VRAM：今いるフレームの近くを、全フレーム残す（逆再生と、少し戻る操作のため）
// - メモリ：決まった間隔の「控え」を残す。いっぱいになったら1つおきに捨て、間隔を2倍にする
// - メモリを使わないときは、VRAMの半分までを控えに使う
// フレームは始まりが0で、始まる前はマイナス。控えにするのは0から後ろだけ
#pragma once
#include <algorithm>
#include <cstddef>
#include <map>
#include <optional>
#include <tuple>
#include <utility>
#include <vector>

namespace f2d {

template <typename State>
class Checkpoints {
public:
	using States = std::map<int, State>;  // フレーム → 状態
	static constexpr int kInterval = 30;  // 間隔が「自動」のとき（フレーム）
	static constexpr size_t kLeast = 2;	  // VRAMに要る数（計算の元と先）。メモリも、これより少なければ使わない

	// interval は0で自動。vram と memory は、置いてよい状態の数。減ったときは、target から遠い物から手放す
	void set_limits(int interval, size_t vram, size_t memory, int target = 0) {
		const Limits asked{ interval > 0 ? interval : kInterval, std::max(vram, kLeast), memory >= kLeast ? memory : 0 };
		if (asked == asked_) return;
		if (asked.interval != asked_.interval) interval_ = asked.interval;
		asked_ = limits_ = asked;
		fit(target);
	}
	// 新しく作れなかったとき：今ある数までにする。続けられなければ false
	bool shrink_vram() {
		if (vram_.size() + spare_vram_.size() < kLeast) return false;
		limits_.vram = vram_.size() + spare_vram_.size();
		return true;
	}
	void shrink_memory() {
		limits_.memory = memory_.size() + spare_memory_.size();
		if (limits_.memory < kLeast) limits_.memory = 0;
		fit(0);
	}

	// 全部を手放す
	void clear() {
		vram_.clear();
		memory_.clear();
		spare_vram_.clear();
		spare_memory_.clear();
		limits_ = asked_;
		interval_ = asked_.interval;
	}
	void clear_vram() {
		vram_.clear();
		spare_vram_.clear();
	}
	void clear_memory() {
		memory_.clear();
		spare_memory_.clear();
	}
	// frame から後ろの状態を捨てる（入れ物は使い回す）
	void drop_from(int frame) {
		while (!vram_.empty() && vram_.rbegin()->first >= frame) recycle(vram_, std::prev(vram_.end()), spare_vram_);
		while (!memory_.empty() && memory_.rbegin()->first >= frame) recycle(memory_, std::prev(memory_.end()), spare_memory_);
		interval_ = asked_.interval;  // 空いたので、また細かく残す
	}

	// target 以前で、いちばん後ろの状態のフレーム
	std::optional<int> nearest(int target) const {
		const auto last = [target](const States& states) -> std::optional<int> {
			const auto after = states.upper_bound(target);
			if (after == states.begin()) return std::nullopt;
			return std::prev(after)->first;
		};
		return std::max(last(vram_), last(memory_));  // なし（nullopt）は、どのフレームよりも小さい
	}

	// VRAMに新しく置く1つ分の場所を空けて、使い回す入れ物を渡す。なければ空の State を渡すので、作って使う
	// target：これから出したいフレーム。in_use：計算の元に使っていて、捨ててはいけないフレーム
	State take_vram(int target, std::optional<int> in_use) {
		if (spare_vram_.empty() && vram_.size() >= limits_.vram) recycle(vram_, victim(target, in_use), spare_vram_);
		return take(spare_vram_);
	}
	void put_vram(int frame, State&& state) {
		vram_.insert_or_assign(frame, std::move(state));
		if (limits_.memory > 0 || !is_checkpoint(frame)) return;
		const auto count = [this] { return static_cast<size_t>(std::count_if(vram_.begin(), vram_.end(), [this](const auto& s) { return is_checkpoint(s.first); })); };
		while (count() > limits_.vram / 2) interval_ *= 2;
	}

	// このフレームをメモリに控えるか。いっぱいなら、間隔を広げて場所を空ける
	bool wants_memory(int frame) {
		if (limits_.memory == 0 || !is_checkpoint(frame) || memory_.count(frame)) return false;
		while (spare_memory_.empty() && memory_.size() >= limits_.memory) widen();
		return is_checkpoint(frame);
	}
	State take_memory() { return take(spare_memory_); }
	void put_memory(int frame, State&& state) { memory_.insert_or_assign(frame, std::move(state)); }

	const States& vram() const { return vram_; }
	const States& memory() const { return memory_; }
	// 使い回すために残している入れ物も入れた数
	size_t vram_total() const { return vram_.size() + spare_vram_.size(); }
	size_t memory_total() const { return memory_.size() + spare_memory_.size(); }
	int interval() const { return interval_; }

private:
	struct Limits {
		int interval = kInterval;
		size_t vram = kLeast, memory = 0;
		bool operator==(const Limits&) const = default;
	};

	bool is_checkpoint(int frame) const { return frame >= 0 && frame % interval_ == 0; }

	static void recycle(States& states, typename States::iterator i, std::vector<State>& spare) {
		spare.push_back(std::move(i->second));
		states.erase(i);
	}
	static State take(std::vector<State>& spare) {
		if (spare.empty()) return State{};
		State s = std::move(spare.back());
		spare.pop_back();
		return s;
	}
	void widen() {
		interval_ *= 2;
		for (auto i = memory_.begin(); i != memory_.end();) {
			const auto next = std::next(i);
			if (!is_checkpoint(i->first)) recycle(memory_, i, spare_memory_);
			i = next;
		}
	}
	// 捨てる状態。target より先の遠い物から、次に、後ろの遠い物から。控えを兼ねる物は最後
	// （先の物は進めば1フレームずつ計算できるが、後ろの物を捨てると、戻るたびに控えから計算し直すため）
	typename States::iterator victim(int target, std::optional<int> in_use) {
		const auto order = [&](int frame) {
			const bool keep = limits_.memory == 0 && is_checkpoint(frame);
			return std::tuple(frame == in_use, keep, frame <= target, -std::abs(frame - target));
		};
		return std::min_element(vram_.begin(), vram_.end(), [&](const auto& a, const auto& b) { return order(a.first) < order(b.first); });
	}
	// 上限に収める
	void fit(int target) {
		while (vram_.size() + spare_vram_.size() > limits_.vram) {
			if (spare_vram_.empty()) vram_.erase(victim(target, std::nullopt));
			else spare_vram_.pop_back();
		}
		while (memory_.size() > limits_.memory) {
			if (limits_.memory == 0) memory_.clear();
			else widen();
		}
		while (memory_.size() + spare_memory_.size() > limits_.memory) spare_memory_.pop_back();
	}

	Limits asked_, limits_;	 // 頼まれた上限と、作れなかったときに減らした上限
	int interval_ = kInterval;
	States vram_, memory_;
	std::vector<State> spare_vram_, spare_memory_;	// 捨てた状態の入れ物
};

} // namespace f2d

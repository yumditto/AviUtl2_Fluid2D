// 診断：過去の絵を作り直せるか（#8）、動画ファイルを直接読めるか（#9）、1を超える明るさ（#14）
#include <algorithm>
#include <chrono>
#include <cmath>
#include <iterator>
#include <utility>

#include "core/alias.h"
#include "core/half.h"
#include "diag.h"
#include "host.h"
#include "log.h"

namespace f2d::diag {

namespace {

using Clock = std::chrono::steady_clock;
double ms_since(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

constexpr LPCWSTR kRebuilt = L"resource:f2d_diag_rebuilt";
constexpr LPCWSTR kLayer = L"resource:f2d_diag_layer";

std::string narrow(const wchar_t* w) {
	const int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
	if (n <= 1) return {};
	std::string s(static_cast<size_t>(n), '\0');
	WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
	s.resize(static_cast<size_t>(n) - 1);
	return s;
}

// 設定の文字列の形をログに出す（1行は1024文字まで。ファイルのパスと長い文字は伏せる）
void log_alias(const Alias& alias) {
	auto lines = [](const std::wstring& title, const std::vector<AliasItem>& items) {
		std::wstring line = title;
		int n = 0;
		for (const auto& i : items) {
			line += L" " + to_wide(i.key) + L"=" + to_wide(value_for_log(i.value)) + L"｜";
			if (line.size() < 700) continue;
			log::info(L"[診断 #8] %ls", line.c_str());
			line = title + L"（続き）";
			if (++n >= 3) return;
		}
		log::info(L"[診断 #8] %ls", line.c_str());
	};
	lines(L"相手の設定：", alias.head);
	for (const auto& e : alias.effects) lines(L"  [" + to_wide(e.section) + L"] " + to_wide(e.name) + L"：", e.items);
}

struct Rebuilt {
	bool input = false;		  // 入力（図形・文字・動画など）を作れた
	int filters = 0, filters_ok = 0;
	double ms = 0.0;
	std::wstring changed;	  // 過去の値に置きかえた項目
};

// 相手の設定を、シーンのフレーム scene_frame の値にして、入力とフィルタ効果を順に実行する
// after_input は、入力を作った直後（フィルタ効果の前）に呼ぶ
template <typename F>
Rebuilt rebuild(FILTER_PROC_VIDEO* video, OBJECT_HANDLE target, const Alias& alias, int scene_frame, F after_input) {
	EDIT_SECTION* edit = video->edit;
	Rebuilt r;
	const int start = edit->get_object_layer_frame(target).start;
	const double frame = frame_base() == FrameBase::Scene ? scene_frame : scene_frame - start;	// 決まっていなければオブジェクト基準とみなす
	const OBJECT_IMAGE_PARAM keep = *video->param;	// exec_effect は今のオブジェクトの位置なども書きかえる（ヘッダー）
	const auto begin = Clock::now();
	for (size_t k = 0; k < alias.effects.size(); k++) {
		const auto& e = alias.effects[k];
		const EFFECT_HANDLE effect = edit->get_effect_handle(target, static_cast<int>(k));
		const LPCWSTR name = effect ? edit->get_effect_name(effect) : nullptr;
		if (!name || narrow(name) != e.name) {
			log::info(L"[診断 #8] 設定の文字列の %d 番目「%ls」と、エフェクトの一覧の「%ls」が合わない", static_cast<int>(k), to_wide(e.name).c_str(), name ? name : L"(なし)");
			continue;
		}
		const std::wstring effect_name = name;	// 後ろの呼び出しで消えるかもしれないので写す
		int type = 0, flag = 0;
		edit->get_effect_type_flag(effect, &type, &flag);
		const bool input = type == EDIT_HANDLE::EFFECT_TYPE_INPUT, filter = type == EDIT_HANDLE::EFFECT_TYPE_FILTER;
		if ((!input && !filter) || !(flag & EDIT_HANDLE::EFFECT_FLAG_VIDEO) || !edit->get_effect_enable(effect)) continue;
		if (filter && !r.input) continue;
		std::vector<std::wstring> names;
		std::vector<std::string> values;
		for (const auto& i : e.items) {
			names.push_back(to_wide(i.key));
			values.push_back(i.value);
			double v = 0.0;
			// 移動のあるトラック（値が , で並ぶ）だけ、そのフレームの値1つに置きかえる
			if (i.value.find(',') == std::string::npos || !edit->get_effect_track_value(effect, names.back().c_str(), frame, &v)) continue;
			values.back() = number_like(v, i.value);
			r.changed += L" " + names.back() + L"=" + to_wide(values.back());
		}
		std::vector<EFFECT_ITEM_PARAM> params;
		for (size_t i = 0; i < names.size(); i++) params.push_back({ names[i].c_str(), values[i].c_str() });
		const bool ok = video->exec_effect(effect_name.c_str(), params.empty() ? nullptr : params.data(), static_cast<int>(params.size()), kRebuilt);
		if (input) {
			r.input = ok;
			if (!ok) {
				log::info(L"[診断 #8] exec_effect「%ls」が失敗", effect_name.c_str());
				break;
			}
			after_input();
		} else {
			r.filters++;
			r.filters_ok += ok ? 1 : 0;
			if (!ok) log::info(L"[診断 #8] exec_effect「%ls」が失敗", effect_name.c_str());
		}
	}
	r.ms = ms_since(begin);
	*video->param = keep;
	return r;
}

const wchar_t* compare_text(const Thumb& a, const Thumb& b, wchar_t (&buffer)[160]) {
	if (!a.ok || !b.ok) return L"比べられない（絵がない）";
	std::swprintf(buffer, std::size(buffer), L"大きさ %dx%d／%dx%d、差の最大 %.1f/255%ls", a.width, a.height, b.width, b.height, thumb_difference(a, b),
				  a.width == b.width && a.height == b.height && thumb_difference(a, b) < 1.5f ? L" → 同じ" : L" → 違う");
	return buffer;
}

} // namespace

bool read_thumb(FILTER_PROC_VIDEO* video, LPCWSTR resource, Thumb& out) {
	out = Thumb{};
	int w = 0, h = 0;
	if (!video->get_image_resource_size(resource, &w, &h) || w <= 0 || h <= 0) return false;
	std::vector<PIXEL_RGBA> pixels(static_cast<size_t>(w) * static_cast<size_t>(h));
	if (!video->get_image_resource_data(resource, pixels.data(), w, h, w * 4, OUTPUT_PIXEL_FORMAT::RGBA)) return false;
	std::array<double, Thumb::kSize * Thumb::kSize * 4> sum{};
	std::array<int, Thumb::kSize * Thumb::kSize> count{};
	for (int y = 0; y < h; y++) {
		const int row = y * Thumb::kSize / h * Thumb::kSize;
		const PIXEL_RGBA* p = pixels.data() + static_cast<size_t>(y) * static_cast<size_t>(w);
		for (int x = 0; x < w; x++) {
			const size_t cell = static_cast<size_t>(row + x * Thumb::kSize / w);
			const double a = p[x].a / 255.0;
			sum[cell * 4 + 0] += p[x].r * a;
			sum[cell * 4 + 1] += p[x].g * a;
			sum[cell * 4 + 2] += p[x].b * a;
			sum[cell * 4 + 3] += p[x].a;
			count[cell]++;
		}
	}
	for (size_t i = 0; i < sum.size(); i++) out.v[i] = static_cast<float>(sum[i] / std::max(count[i / 4], 1));
	out.width = w;
	out.height = h;
	out.ok = true;
	return true;
}

float thumb_difference(const Thumb& a, const Thumb& b) {
	float most = 0.0f;
	for (size_t i = 0; i < a.v.size(); i++) most = std::max(most, std::abs(a.v[i] - b.v[i]));
	return most;
}

void check_rebuild(FILTER_PROC_VIDEO* video, FluidState& s, int target_layer) {
	EDIT_SECTION* edit = video->edit;
	const OBJECT_HANDLE target = video->get_image_object(target_layer, 0.0);
	if (!edit || !target || !edit->get_object_alias || !edit->get_effect_handle || !edit->get_effect_type_flag || !video->exec_effect) return;
	const char* text = edit->get_object_alias(target);
	if (!text) {
		log::info(L"[診断 #8] 相手の設定の文字列を読めない");
		return;
	}
	const std::string copied = text;  // 次に文字列を返す関数を呼ぶと消えるので写す
	const Alias alias = parse_alias(copied);
	if (s.target_alias != hash_text(copied)) {
		s.target_alias = hash_text(copied);
		log_alias(alias);
	}
	const int now = video->object->frame + video->object->frame_s;
	auto layer_thumb = [&](const wchar_t* suffix) {
		Thumb t;
		wchar_t source[32];
		std::swprintf(source, std::size(source), L"layer:%d%ls", target_layer, suffix);
		if (video->copy_image_resource(kLayer, source)) read_thumb(video, kLayer, t);
		video->release_image_resource(kLayer);
		return t;
	};
	wchar_t b1[160], b2[160];

	// 今のフレーム：作り直した絵と、本体が描いた絵を比べる
	Thumb input, all;
	const Rebuilt r = rebuild(video, target, alias, now, [&] { read_thumb(video, kRebuilt, input); });
	if (r.input) read_thumb(video, kRebuilt, all);
	log::info(L"[診断 #8] 今のフレームを作り直す：入力=%ls、フィルタ効果 %d / %d、%.1f ms（読み戻しも入れた時間）。置きかえた項目：%ls", r.input ? L"できた" : L"できない", r.filters_ok, r.filters, r.ms,
			  r.changed.empty() ? L"なし" : r.changed.c_str());
	log::info(L"[診断 #8]   入力だけ（layer:N と比べる）：%ls", compare_text(input, layer_thumb(L""), b1));
	log::info(L"[診断 #8]   フィルタ効果まで（layer:N+ と比べる）：%ls", compare_text(all, layer_thumb(L"+"), b2));

	// 過去のフレーム：そのとき描かれた絵（覚えておいた物）と比べる
	const int past = now - PastCheck::kBack;
	const auto seen = s.target_images.find(past), current = s.target_images.find(now);
	if (seen == s.target_images.end()) {
		log::info(L"[診断 #8] %d フレーム前の絵をまだ見ていない（少し再生してから「調べる」を押す）", PastCheck::kBack);
	} else {
		Thumb old;
		const Rebuilt q = rebuild(video, target, alias, past, [] {});
		if (q.input) read_thumb(video, kRebuilt, old);
		const float moved = current != s.target_images.end() ? thumb_difference(seen->second, current->second) : 0.0f;
		log::info(L"[診断 #8] %d フレーム前を作り直す：%ls（相手の絵は、この間に最大 %.1f/255 変わった%ls）。置きかえた項目：%ls", PastCheck::kBack,
				  compare_text(old, seen->second, b1), moved, moved < 1.5f ? L"。動かない相手では判定できない" : L"", q.changed.empty() ? L"なし" : q.changed.c_str());
	}
	video->release_image_resource(kRebuilt);
}

void check_video_file(FILTER_PROC_VIDEO* video, OBJECT_HANDLE target) {
	CACHE_HANDLE* cache = host().cache;
	const char* text = video->edit->get_object_alias(target);
	if (!cache || !cache->get_video_file_info || !cache->get_video_file_cache_by_time || !text) {
		log::info(L"[診断 #9] キャッシュの関数か、相手の設定がない");
		return;
	}
	const Alias alias = parse_alias(text);
	for (const auto& e : alias.effects) {
		for (const auto& i : e.items) {
			if (!looks_like_path(i.value)) continue;
			const std::wstring file = to_wide(i.value);
			VIDEO_INFO info{};
			if (!cache->get_video_file_info(file.c_str(), &info, sizeof(info)) || info.frame_num <= 1) continue;
			log::info(L"[診断 #9] 相手の動画：%dx%d、%d フレーム、%.2f 秒（%ls）", info.width, info.height, info.frame_num, info.total_time,
					  host().saving() ? L"書き出し中" : L"書き出し中ではない");
			for (const double at : { 0.1, 0.5, 0.9, 0.1 }) {
				const double time = info.total_time * at;
				const auto start = Clock::now();
				const CACHE_FILE_IMAGE image = cache->get_video_file_cache_by_time(file.c_str(), 0, time);
				const double ms = ms_since(start);
				unsigned long long hash = 0;
				if (image) hash = hash_text({ static_cast<const char*>(image.buffer) + static_cast<size_t>(image.pitch) * static_cast<size_t>(image.height / 2),
											  static_cast<size_t>(image.pitch) });
				log::info(L"[診断 #9]   %.2f 秒の絵：%ls %dx%d 形式=%d %.1f ms 中身の番号=%04llx", time, image ? L"読めた" : L"読めない", image.width, image.height,
						  static_cast<int>(image.format), ms, hash & 0xffff);
			}
			return;
		}
	}
	log::info(L"[診断 #9] 相手は動画ファイルではない");
}

void check_bright(FILTER_PROC_VIDEO* video) {
	constexpr LPCWSTR kBright = L"resource:f2d_diag_bright";
	constexpr int kSize = 64;
	constexpr uint16_t kFour = 0x4400, kOne = 0x3c00;  // 16bit小数の 4.0 と 1.0
	std::vector<uint16_t> pixels;
	for (int i = 0; i < kSize * kSize; i++) pixels.insert(pixels.end(), { kFour, kFour, kFour, kOne });
	const OBJECT_IMAGE_PARAM keep = *video->param;
	EFFECT_ITEM_PARAM blur[] = { { L"範囲", "2" } };	 // 名前はヘッダーの例（get_object_item_value）にある物
	const bool made = video->set_image_resource_data(kBright, pixels.data(), kSize, kSize, kSize * 8, INPUT_PIXEL_FORMAT::HF64);
	const bool ran = made && video->exec_effect(L"ぼかし", blur, 1, kBright);
	*video->param = keep;
	int w = 0, h = 0;
	if (!ran || !video->get_image_resource_size(kBright, &w, &h)) {
		log::info(L"[診断 #14] 明るさ4の絵に「ぼかし」を掛ける：%ls", made ? L"exec_effect が失敗" : L"絵を作れない");
	} else {
		std::vector<uint16_t> out(static_cast<size_t>(w) * static_cast<size_t>(h) * 4);
		const bool read = video->get_image_resource_data(kBright, out.data(), w, h, w * 8, OUTPUT_PIXEL_FORMAT::HF64);
		const double center = read ? half_to_float(out[(static_cast<size_t>(h / 2) * static_cast<size_t>(w) + static_cast<size_t>(w / 2)) * 4]) : -1.0;
		log::info(L"[診断 #14] 明るさ4の絵に「ぼかし」を掛けたあとの真ん中：%.3f → %ls", center, center > 3.5 ? L"1を超えたまま" : L"1で切られるか、変わった");
	}
	video->release_image_resource(kBright);
}

} // namespace f2d::diag

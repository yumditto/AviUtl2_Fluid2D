#include "diag_rebuild.h"

#include <algorithm>
#include <cmath>
#include <iterator>

#include "diag.h"
#include "host.h"
#include "log.h"

namespace f2d::diag {

namespace {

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

// 移動のある項目（値が , で並ぶ）の、そのフレームの値
std::string value_at(EDIT_SECTION* edit, EFFECT_HANDLE effect, const std::wstring& name, const std::string& value, double frame) {
	double v = 0.0;
	if (value.find(',') == std::string::npos || !edit->get_effect_track_value(effect, name.c_str(), frame, &v)) return value;
	return number_like(v, value);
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

bool read_layer_thumb(FILTER_PROC_VIDEO* video, int layer, Thumb& out) {
	out = Thumb{};
	wchar_t source[32];
	std::swprintf(source, std::size(source), L"layer:%d+", layer);
	const bool ok = video->copy_image_resource(kLayer, source) && read_thumb(video, kLayer, out);
	video->release_image_resource(kLayer);
	return ok;
}

float thumb_distance(const Thumb& a, const Thumb& b) {
	if (!a.ok || !b.ok) return 999.0f;
	float most = static_cast<float>(std::max(std::abs(a.width - b.width), std::abs(a.height - b.height)));
	for (size_t i = 0; i < a.v.size(); i++) most = std::max(most, std::abs(a.v[i] - b.v[i]));
	return most;
}

Rebuilt rebuild(FILTER_PROC_VIDEO* video, OBJECT_HANDLE target, const Alias& alias, int scene_frame, const std::vector<AliasItem>& force) {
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
			const auto forced = std::find_if(force.begin(), force.end(), [&](const AliasItem& f) { return f.key == i.key; });
			values.push_back(input && forced != force.end() ? forced->value : value_at(edit, effect, names.back(), i.value, frame));
			if (values.back() != i.value) r.changed += L" " + names.back() + L"=" + to_wide(values.back());
		}
		std::vector<EFFECT_ITEM_PARAM> params;
		for (size_t i = 0; i < names.size(); i++) params.push_back({ names[i].c_str(), values[i].c_str() });
		const bool ok = video->exec_effect(effect_name.c_str(), params.empty() ? nullptr : params.data(), static_cast<int>(params.size()), kRebuilt);
		if (!ok) log::info(L"[診断 #8] exec_effect「%ls」が失敗", effect_name.c_str());
		if (input) {
			r.input = ok;
			if (!ok) break;
		} else {
			r.filters++;
			r.filters_ok += ok ? 1 : 0;
		}
	}
	r.ms = ms_since(begin);
	*video->param = keep;
	if (r.input) read_thumb(video, kRebuilt, r.thumb);
	video->release_image_resource(kRebuilt);
	return r;
}

void log_alias(const Alias& alias) {
	// ログの1行は1024文字まで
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

void check_video_file(const Alias& alias) {
	CACHE_HANDLE* cache = host().cache;
	if (!cache || !cache->get_video_file_info || !cache->get_video_file_cache_by_time) return;
	for (const auto& e : alias.effects) {
		for (const auto& i : e.items) {
			if (!looks_like_path(i.value)) continue;
			const std::wstring file = to_wide(i.value);
			VIDEO_INFO info{};
			if (!cache->get_video_file_info(file.c_str(), &info, sizeof(info)) || info.frame_num <= 1 || info.total_time <= 0.0) continue;
			const double frame_seconds = info.total_time / info.frame_num;
			double first = 0.0, sum = 0.0, most = 0.0;
			int ok = 0;
			constexpr int kFrames = 15;
			for (int n = 0; n < kFrames; n++) {	 // 途中の場所から、続けて読む
				const auto start = Clock::now();
				const CACHE_FILE_IMAGE image = cache->get_video_file_cache_by_time(file.c_str(), 0, info.total_time * 0.3 + (n + 0.5) * frame_seconds);
				const double ms = ms_since(start);
				ok += image ? 1 : 0;
				if (n == 0) {
					first = ms;
					continue;
				}
				sum += ms;
				most = std::max(most, ms);
			}
			log::info(L"[診断 #9] 動画ファイルを直接読む：%dx%d、続いた %d フレームで、最初 %.1f ms、あとは平均 %.1f ms・最大 %.1f ms（読めた %d）", info.width, info.height, kFrames, first,
					  sum / (kFrames - 1), most, ok);
			return;
		}
	}
}

} // namespace f2d::diag

#include "host.h"

#include <map>

namespace f2d {

Host& host() {
	static Host h;
	return h;
}

Gpu& gpu() {
	static Gpu* g = new Gpu();	// 効果のデータより先に消えないように、消さない（中身は UninitializePlugin で放す）
	return *g;
}

std::string object_text(const FILTER_PROC_VIDEO& video, OBJECT_HANDLE object) {
	static std::mutex mutex;
	static std::map<OBJECT_HANDLE, std::string> texts;	// 描画 rendering の中で読んだ物
	static int64_t rendering = 0;
	const std::lock_guard lock(mutex);
	if (rendering != video.scene->rendering_id) texts.clear();
	rendering = video.scene->rendering_id;
	if (const auto held = texts.find(object); video.object->index != 0 && held != texts.end()) return held->second;
	const char* const text = object ? video.edit->get_object_alias(object) : nullptr;
	return texts[object] = text ? text : "";
}

} // namespace f2d

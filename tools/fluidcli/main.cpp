// AviUtl2 なしで流体を計算し、連番のPNGにする（絵を見て確かめるため）
//   fluidcli 出力先のフォルダー [名前=値 …]
//   例：fluidcli out width=1280 height=720 last=119 view=velocity,heat
//   x=-500,500 のように2つ書くと、最初のフレームから最後のフレームまで、まっすぐ動かす
//   「速さ」は flow_speed、「渦」は swirl、「乱れ」は turbulence（1=画面の100）。ほかの名前は、下の tracks を見る
//   発生源は4つまで。2.x=100 のように、番号を付けて書く（1番目は付けなくてよい）。kind は point・line・ring・box・bottom・top・left・right・layer
//   layer は picture=名前 picture_size=幅x高さ channel=alpha（luma・color）で、RGBA 8bit をそのまま並べたファイル（乗算しないアルファ）を発生源にする
//   名前に %d があれば、フレームの番号に置きかえて、フレームごとに読む。box_width・box_height は拡大率（1=等倍）
//   障害物も4つまで。w1.kind=circle w1.x=100 w1.size=150 のように書く。kind は circle・box・layer。size・box_width・box_height・angle・slip（1=100%）・invert=1
//   力の場も4つまで。f1.kind=swirl f1.x=100 f1.size=300 のように書く。kind は pull・push・swirl・wind。strength（1=100%）・direction・blur（1=100%）
//   sheet.picture=名前 sheet.picture_size=幅x高さ を書くと「流体化」。sheet.melt・sheet.flow（1=100%）、sheet.x・sheet.y・sheet.scale・sheet.angle（絵の置き方）、
//   sheet.restore・sheet.left（1=100%）、sheet.begin（絵が動き始めるフレーム）、sheet.shape=0（画面全体に絵があるとみなす）、sheet.goes_on=1（絵の外を、縁の色の続きにする）、sheet.emit=1（絵を出し続ける）、sheet.bleed（にじみ。1=100%）、sheet.edge=48（流れ出る端を、その幅で透明にする）
//   見た目：style=smoke（ink・paint）、absorb・bleed・pool（1=100%）、density・contrast・shadow・relief・light_strength・gradient_width・glow（1=100%）、softness（1=画面の100）、light_direction、shadow_color・light_color（16進の6桁）、exposure、glow_size、
//   coloring=amount（heat・speed）と gradient=000000,ff8000,ffffff（色を「,」で並べる）
//   絵は「view の名前_フレーム番号.png」。view を並べると、1回の計算で全部を書く
#include <d3d11.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <memory>
#include <sstream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#ifdef __GNUC__
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
#include "core/half.h"
#include "core/sheet.h"
#include "sim/look.h"
#include "sim/readback.h"
#include "sim/simulation.h"
#include "stb_image_write.h"

using namespace f2d;
using namespace f2d::sim;

namespace {

int fail(const std::wstring& error) {
	std::fprintf(stderr, "%ls\n", error.c_str());
	return 1;
}

// 発生源か障害物にする絵のファイル
struct PictureFile {
	std::string name;
	int width = 0, height = 0;

	bool moving() const { return name.find("%d") != std::string::npos; }
	// index は、発生源なら0〜3、障害物なら4〜7
	uint64_t id(size_t index, int frame) const { return (index + 1) * 1000000 + (moving() ? static_cast<uint64_t>(std::max(frame, 0)) : 0); }
	// 本体と同じ、乗算済みアルファの16bit小数の画像にする
	bool read(Device& device, int frame, Device::Texture& image, std::wstring& error) const {
		std::string path = name;
		if (moving()) path.replace(path.find("%d"), 2, std::to_string(std::max(frame, 0)));
		const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height) * 4;
		std::vector<unsigned char> bytes(count);
		std::FILE* const file = std::fopen(path.c_str(), "rb");
		const bool whole = file && count > 0 && std::fread(bytes.data(), 1, count, file) == count;
		if (file) std::fclose(file);
		if (!whole) {
			error = L"レイヤーの絵を読めない";
			return false;
		}
		std::vector<uint16_t> pixels(count);
		for (size_t i = 0; i < count; i++) pixels[i] = float_to_half(static_cast<float>(bytes[i]) / 255.0f * (i % 4 == 3 ? 1.0f : static_cast<float>(bytes[i | 3]) / 255.0f));
		if (!device.create_texture(static_cast<UINT>(width), static_cast<UINT>(height), DXGI_FORMAT_R16G16B16A16_FLOAT, image, error)) return false;
		device.context()->UpdateSubresource(image.texture.Get(), 0, nullptr, pixels.data(), static_cast<UINT>(width) * 8, 0);
		return true;
	}
	// 読んで、残す
	bool load(Device& device, Pictures& pictures, size_t index, int frame, Channel channel, std::wstring& error) const {
		Device::Texture image;
		return read(device, frame, image, error) && pictures.add(device, id(index, frame), image.texture.Get(), channel, 1.0, 0, error);
	}
};

} // namespace

int main(int argc, char** argv) {
	Record record;
	SimSetup& setup = record.setup;
	FrameParams begin, end;	 // 始めと終わりの値。間はまっすぐ移る
	LookParams look_params;
	int first = 0, last = 119, step = 1;
	std::vector<std::pair<std::string, View>> outputs;
	bool hardware = false;
	PictureFile files[kMaxSources + kMaxObstacles + 1];	 // 最後の1つは「流体化」する絵
	PictureFile& sheet = files[kMaxSources + kMaxObstacles];
	bool sheet_shape = true;
	SheetLook sheet_look;
	std::pair<float, float> restore{};
	const std::map<std::string, View> views = { { "result", View::Result }, { "velocity", View::Velocity }, { "pressure", View::Pressure }, { "heat", View::Heat }, { "source", View::Source }, { "obstacle", View::Obstacle }, { "map", View::FlowMap } };
	std::map<std::string, int*> ints = { { "width", &setup.width }, { "height", &setup.height }, { "rate", &setup.rate }, { "scale", &setup.scale },
										 { "first", &first },		{ "last", &last },			 { "step", &step },		  { "substeps", &setup.substeps } };
	std::map<std::string, double*> numbers = { { "cell", &setup.cell }, { "texel", &setup.texel }, { "preroll", &setup.preroll }, { "density", &look_params.density },
										   { "contrast", &look_params.contrast }, { "absorb", &look_params.absorb }, { "bleed", &look_params.bleed }, { "pool", &look_params.pool }, { "softness", &look_params.softness }, { "shadow", &look_params.shadow }, { "relief", &look_params.relief },
										   { "light_direction", &look_params.light_direction }, { "light_strength", &look_params.light_strength }, { "gradient_width", &look_params.gradient_width },
										   { "exposure", &look_params.exposure }, { "glow", &look_params.glow }, { "glow_size", &look_params.glow_size } };
	const std::map<std::string, double FrameParams::*> tracks = {
		{ "flow_speed", &FrameParams::speed }, { "buoyancy", &FrameParams::buoyancy }, { "weight", &FrameParams::weight }, { "up", &FrameParams::up }, { "swirl", &FrameParams::swirl },
		{ "cooling", &FrameParams::cooling }, { "fade", &FrameParams::fade }, { "damping", &FrameParams::damping }, { "wind", &FrameParams::wind }, { "wind_direction", &FrameParams::wind_direction },
		{ "viscosity", &FrameParams::viscosity }, { "diffusion", &FrameParams::diffusion }, { "turbulence", &FrameParams::turbulence }, { "turb_size", &FrameParams::turb_size },
		{ "turb_change", &FrameParams::turb_change }, { "turb_detail", &FrameParams::turb_detail }, { "turb_seed", &FrameParams::turb_seed },
	};
	using S = SourceParams;
	const std::map<std::string, float S::*> source_tracks = {
		{ "x", &S::x },			  { "y", &S::y },			{ "x2", &S::x2 },				{ "y2", &S::y2 },		{ "size", &S::size },	{ "box_width", &S::width },
		{ "box_height", &S::height }, { "angle", &S::angle },	{ "blur", &S::blur },			{ "smoke", &S::smoke }, { "heat", &S::heat },	{ "speed", &S::speed },
		{ "direction", &S::direction }, { "radial", &S::radial }, { "inherit", &S::inherit }, { "start", &S::start }, { "end", &S::end },	{ "interval", &S::interval },
		{ "length", &S::length }, { "noise", &S::noise },	{ "noise_size", &S::noise_size },
	};
	const std::map<std::string, float SheetParams::*> sheet_tracks = { { "melt", &SheetParams::melt }, { "flow", &SheetParams::flow } };
	const std::map<std::string, float Pose::*> pose_tracks = { { "x", &Pose::x }, { "y", &Pose::y }, { "angle", &Pose::angle }, { "scale_x", &Pose::scale_x }, { "scale_y", &Pose::scale_y } };
	using O = ObstacleParams;
	const std::map<std::string, float O::*> obstacle_tracks = { { "x", &O::x }, { "y", &O::y }, { "size", &O::width }, { "box_width", &O::width }, { "box_height", &O::height }, { "angle", &O::angle }, { "slip", &O::slip } };
	using G = ForceParams;
	const std::map<std::string, float G::*> force_tracks = { { "x", &G::x }, { "y", &G::y }, { "size", &G::size }, { "strength", &G::strength }, { "direction", &G::direction }, { "blur", &G::blur } };
	// 選ぶ値
	const auto kind = [](S& s, const std::string& v) {
		const std::map<std::string, SourceKind> names = { { "none", SourceKind::None }, { "point", SourceKind::Point }, { "line", SourceKind::Line }, { "ring", SourceKind::Ring }, { "box", SourceKind::Box }, { "bottom", SourceKind::Edge }, { "top", SourceKind::Edge }, { "left", SourceKind::Edge }, { "right", SourceKind::Edge }, { "layer", SourceKind::Layer } };
		if (!names.count(v)) return false;
		s.kind = names.at(v);
		s.edge = v == "top" ? Edge::Top : v == "left" ? Edge::Left : v == "right" ? Edge::Right : Edge::Bottom;
		return true;
	};
	// 「1つの値」か「始めと終わりの値」
	const auto range = [](const std::string& text) {
		const size_t comma = text.find(',');
		const double a = std::atof(text.c_str());
		return std::pair(a, comma == std::string::npos ? a : std::atof(text.c_str() + comma + 1));
	};
	// 16進の6桁の色
	const auto color_of = [](const std::string& text) {
		const long c = std::strtol(text.c_str(), nullptr, 16);
		return LookParams::Color{ static_cast<float>(c >> 16 & 255) / 255.0f, static_cast<float>(c >> 8 & 255) / 255.0f, static_cast<float>(c & 255) / 255.0f };
	};
	if (argc < 2) return fail(L"使い方：fluidcli 出力先のフォルダー [名前=値 …]");
	for (int i = 2; i < argc; i++) {
		const std::string arg = argv[i];
		const size_t at = arg.find('=');
		const std::string name = arg.substr(0, at), value = at == std::string::npos ? "" : arg.substr(at + 1);
		// 「2.x=100」は、2番目の発生源
		const bool numbered = name.size() > 2 && name[1] == '.' && name[0] >= '1' && name[0] < '1' + kMaxSources;
		const size_t source = numbered ? static_cast<size_t>(name[0] - '1') : 0;
		const std::string part = numbered ? name.substr(2) : name;
		// 「w2.x=100」は、2番目の障害物
		if (name.size() > 3 && name[0] == 'w' && name[2] == '.' && name[1] >= '1' && name[1] < '1' + kMaxObstacles) {
			const size_t k = static_cast<size_t>(name[1] - '1');
			const std::string key = name.substr(3);
			O& o = begin.obstacles[k];
			PictureFile& file = files[kMaxSources + k];
			const std::map<std::string, ObstacleKind> kinds = { { "circle", ObstacleKind::Circle }, { "box", ObstacleKind::Box }, { "layer", ObstacleKind::Layer } };
			setup.solid = true;
			if (obstacle_tracks.count(key)) std::tie(o.*obstacle_tracks.at(key), end.obstacles[k].*obstacle_tracks.at(key)) = range(value);
			else if (key == "kind" && kinds.count(value)) o.kind = kinds.at(value);
			else if (key == "invert") o.invert = value == "1";
			else if (key == "picture") file.name = value;
			else if (key == "picture_size") std::sscanf(value.c_str(), "%dx%d", &file.width, &file.height);
			else if (key == "channel" && (value == "alpha" || value == "luma")) o.channel = value == "luma" ? Channel::Luma : Channel::Alpha;
			else return fail(L"分からない引数がある");
		}
		else if (name.rfind("sheet.", 0) == 0) {
			const std::string key = name.substr(6);
			setup.map = !setup.dye;
			if (sheet_tracks.count(key)) std::tie(begin.sheet.*sheet_tracks.at(key), end.sheet.*sheet_tracks.at(key)) = range(value);
			else if (pose_tracks.count(key)) std::tie(begin.sheet.pose.*pose_tracks.at(key), end.sheet.pose.*pose_tracks.at(key)) = range(value);
			else if (key == "scale") std::tie(begin.sheet.pose.scale_x, end.sheet.pose.scale_x) = std::tie(begin.sheet.pose.scale_y, end.sheet.pose.scale_y) = range(value);
			else if (key == "picture") sheet.name = value;
			else if (key == "picture_size") std::sscanf(value.c_str(), "%dx%d", &sheet.width, &sheet.height);
			else if (key == "begin") setup.begin = std::atoi(value.c_str());
			else if (key == "restore") restore = range(value);
			else if (key == "left") sheet_look.left = std::atof(value.c_str());
			else if (key == "goes_on") sheet_look.goes_on = value == "1";
			else if (key == "bleed") sheet_look.bleed = std::atof(value.c_str());
			else if (key == "edge") sheet_look.edge = std::atof(value.c_str());
			else if (key == "shape") sheet_shape = value == "1";
			else if (key == "emit") setup.dye = setup.tint = value == "1", setup.map = !setup.dye;
			else return fail(L"分からない引数がある");
		}
		// 「f2.x=100」は、2番目の力の場
		else if (name.size() > 3 && name[0] == 'f' && name[2] == '.' && name[1] >= '1' && name[1] < '1' + kMaxForces) {
			const size_t k = static_cast<size_t>(name[1] - '1');
			const std::string key = name.substr(3);
			const std::map<std::string, ForceKind> kinds = { { "pull", ForceKind::Pull }, { "push", ForceKind::Push }, { "swirl", ForceKind::Swirl }, { "wind", ForceKind::Wind } };
			if (force_tracks.count(key)) std::tie(begin.forces[k].*force_tracks.at(key), end.forces[k].*force_tracks.at(key)) = range(value);
			else if (key == "kind" && kinds.count(value)) begin.forces[k].kind = kinds.at(value);
			else return fail(L"分からない引数がある");
		}
		else if (ints.count(name)) *ints[name] = std::atoi(value.c_str());
		else if (numbers.count(name)) *numbers[name] = std::atof(value.c_str());
		else if (tracks.count(name)) std::tie(begin.*tracks.at(name), end.*tracks.at(name)) = range(value);
		else if (source_tracks.count(part)) {
			std::tie(begin.sources[source].*source_tracks.at(part), end.sources[source].*source_tracks.at(part)) = range(value);
			if (begin.sources[source].kind == SourceKind::None) begin.sources[source].kind = SourceKind::Point;
		}
		else if (part == "kind" && kind(begin.sources[source], value)) {}
		else if (part == "timing" && (value == "always" || value == "once" || value == "interval"))
			begin.sources[source].timing = value == "once" ? Timing::Once : value == "interval" ? Timing::Interval : Timing::Always;
		else if (part == "picture") files[source].name = value;
		else if (part == "picture_size") std::sscanf(value.c_str(), "%dx%d", &files[source].width, &files[source].height);
		else if (part == "channel" && (value == "alpha" || value == "luma" || value == "color")) {
			begin.sources[source].channel = value == "luma" ? Channel::Luma : value == "color" ? Channel::Color : Channel::Alpha;
			setup.tint = setup.tint || value == "color";
		}
		else if (part == "color") look_params.colors[source] = color_of(value);
		else if (name == "shadow_color") look_params.shadow_color = color_of(value);
		else if (name == "light_color") look_params.light_color = color_of(value);
		else if (name == "style" && (value == "smoke" || value == "ink" || value == "paint")) look_params.style = value == "ink" ? Style::Ink : value == "paint" ? Style::Paint : Style::Smoke;
		else if (name == "coloring" && (value == "source" || value == "amount" || value == "heat" || value == "speed"))
			look_params.coloring = value == "amount" ? Coloring::Amount : value == "heat" ? Coloring::Heat : value == "speed" ? Coloring::Speed : Coloring::Source;
		else if (name == "gradient") {	// 色を「,」で並べる。位置は等しい間隔
			std::stringstream list(value);
			std::vector<LookParams::Color> found;
			for (std::string v; std::getline(list, v, ',') && found.size() < kMaxStops;) found.push_back(color_of(v));
			look_params.stops = static_cast<int>(found.size());
			for (size_t i = 0; i < found.size(); i++) look_params.gradient[i] = { found[i], static_cast<float>(i) / static_cast<float>(std::max<size_t>(found.size() - 1, 1)) };
		}
		else if (name == "border") {  // 左・上・右・下を、open、wall、loop の頭文字で。例：border=wowo
			const auto of = [&](size_t i) { return i < value.size() && value[i] == 'w' ? Border::Wall : i < value.size() && value[i] == 'l' ? Border::Loop : Border::Open; };
			setup.borders = { of(0), of(1), of(2), of(3) };
		}
		else if (name == "view") {
			std::stringstream names(value);
			for (std::string v; std::getline(names, v, ',');)
				if (views.count(v)) outputs.push_back({ v, views.at(v) });
		}
		else if (name == "fine") setup.fine = value == "1";
		else if (name == "turb_inside") begin.turb_inside = value == "1";
		else if (name == "gpu") hardware = value == "1";
		else return fail(L"分からない引数がある");
	}
	if (outputs.empty()) return fail(L"view に result、velocity、pressure、heat、source のどれかを書いてください");

	if (setup.dye) {  // 「流体化」する絵を、1番目の発生源にする
		begin.sources = {};
		begin.sources[0] = sheet_source({});
		files[0] = sheet;
	}
	record.frames.assign(static_cast<size_t>(std::max(last, 0)) + 1, begin);
	for (int i = 1; i <= last; i++) {
		FrameParams& p = record.frames[static_cast<size_t>(i)];
		const double t = static_cast<double>(i) / last;
		for (const auto& [name, value] : tracks) p.*value = std::lerp(begin.*value, end.*value, t);
		for (const auto& [name, value] : sheet_tracks) p.sheet.*value = std::lerp(begin.sheet.*value, end.sheet.*value, static_cast<float>(t));
		for (const auto& [name, value] : pose_tracks) p.sheet.pose.*value = std::lerp(begin.sheet.pose.*value, end.sheet.pose.*value, static_cast<float>(t));
		for (size_t k = 0; k < kMaxSources; k++)
			for (const auto& [name, value] : source_tracks) p.sources[k].*value = std::lerp(begin.sources[k].*value, end.sources[k].*value, static_cast<float>(t));
		for (size_t k = 0; k < kMaxForces; k++)
			for (const auto& [name, value] : force_tracks) p.forces[k].*value = std::lerp(begin.forces[k].*value, end.forces[k].*value, static_cast<float>(t));
		for (size_t k = 0; k < kMaxObstacles; k++)
			for (const auto& [name, value] : obstacle_tracks) p.obstacles[k].*value = std::lerp(begin.obstacles[k].*value, end.obstacles[k].*value, static_cast<float>(t));
	}
	for (int i = 0; i <= last; i++) {
		for (size_t k = 0; k < kMaxSources; k++) {
			if (begin.sources[k].kind != SourceKind::Layer) continue;
			SourceParams& s = record.frames[static_cast<size_t>(i)].sources[k];
			if (setup.dye) s = sheet_source(record.frames[static_cast<size_t>(i)].sheet.pose);
			s.picture = files[k].id(k, i);
			s.body = 1;
		}
		for (size_t k = 0; k < kMaxObstacles; k++) {
			if (begin.obstacles[k].kind != ObstacleKind::Layer) continue;
			O& o = record.frames[static_cast<size_t>(i)].obstacles[k];
			o.picture = files[kMaxSources + k].id(kMaxSources + k, i);
			o.body = 1;
		}
	}
	if (setup.map)
		for (FrameParams& p : record.frames) {
			p.sources[0].kind = SourceKind::None;
			if (sheet_shape) p.sheet.picture = sheet.id(0, 0);	// 形は、始まりの絵で決める
		}
	record.link_motion();
	record.shorten();
	const auto shared = std::make_shared<const Record>(record);

	ComPtr<ID3D11Device> d3d;
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
	HRESULT hr = D3D11CreateDevice(nullptr, hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
	if (FAILED(hr)) return fail(hr_text(L"D3D11CreateDevice", hr));
	Device device;
	std::wstring error;
	if (!device.attach(d3d.Get(), error)) return fail(error);
	const StateScope scope(device);
	Device::Texture target;
	const UINT w = static_cast<UINT>(setup.width), h = static_cast<UINT>(setup.height);
	if (!device.create_texture(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, target, error)) return fail(error);

	Pictures pictures;
	if (setup.map && !sheet.load(device, pictures, 0, 0, Channel::Alpha, error)) return fail(error);
	Simulation simulation;
	Look look;
	double sum = 0.0;
	int measured = 0;
	for (int frame = first; frame <= last; frame += step) {
		for (;;) {
			if (!simulation.advance(device, shared, frame, {}, error, Simulation::kNoLimit, &pictures)) return fail(error);
			if (!simulation.lacks()) break;
			const int at = *simulation.lacks();
			for (size_t k = 0; k < kMaxSources + kMaxObstacles; k++) {
				const bool source = k < kMaxSources;
				const O& o = begin.obstacles[source ? 0 : k - kMaxSources];
				if (source ? begin.sources[k].kind != SourceKind::Layer : o.kind != ObstacleKind::Layer) continue;
				if (!pictures.has(files[k].id(k, at)) && !files[k].load(device, pictures, k, at, source ? begin.sources[k].channel : o.channel, error)) return fail(error);
			}
		}
		for (const double ms : simulation.take_times()) sum += ms, measured++;
		for (const auto& [name, view] : outputs) {
			if (setup.sheet() && (view == View::Result || view == View::FlowMap)) {
				Device::Texture image;
				if (!sheet.read(device, frame, image, error)) return fail(error);
				sheet_look.picture = image.srv.Get();
				sheet_look.restore = last > 0 ? std::lerp(restore.first, restore.second, static_cast<float>(frame) / static_cast<float>(last)) : restore.first;
				sheet_look.width = image.width;
				sheet_look.height = image.height;
				sheet_look.pose = shared->at(frame).sheet.pose;
				if (!look.draw_sheet(device, simulation.solver(), simulation.state(), sheet_look, view == View::FlowMap, target.texture.Get(), error)) return fail(error);
			} else if (!look.draw(device, simulation.solver(), simulation.state(), view, look_params, target.texture.Get(), error)) return fail(error);
			Pixels pixels;
			if (!read_texture(device, target.texture.Get(), pixels, error)) return fail(error);
			for (size_t i = 0; i < pixels.values.size(); i += 4) {	 // PNG は乗算しないアルファ
				float* const v = &pixels.values[i];
				for (int c = 0; c < 3 && v[3] > 0.0f; c++) v[c] /= v[3];
			}
			std::vector<unsigned char> bytes(pixels.values.size());
			std::transform(pixels.values.begin(), pixels.values.end(), bytes.begin(), [](float v) { return static_cast<unsigned char>(std::lround(std::clamp(v, 0.0f, 1.0f) * 255.0f)); });
			char number[16];
			std::snprintf(number, sizeof(number), "_%05d.png", frame);
			const std::string path = std::string(argv[1]) + "/" + name + number;
			if (!stbi_write_png(path.c_str(), setup.width, setup.height, 4, bytes.data(), setup.width * 4)) return fail(L"PNGを書けない（フォルダーがあるか確かめてください）");
		}
	}
	if (measured) std::printf("1フレームの計算：平均 %.2f ms（%d フレーム）\n", sum / measured, measured);
	return 0;
}

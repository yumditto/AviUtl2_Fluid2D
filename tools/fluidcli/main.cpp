// AviUtl2 なしで流体を計算し、連番のPNGにする（絵を見て確かめるため）
//   fluidcli 出力先のフォルダー [名前=値 …]
//   例：fluidcli out width=1280 height=720 last=119 view=velocity,heat
//   絵は「view の名前_フレーム番号.png」。view を並べると、1回の計算で全部を書く
#include <d3d11.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#ifdef __GNUC__
#pragma GCC diagnostic ignored "-Wmissing-field-initializers"
#endif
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

} // namespace

int main(int argc, char** argv) {
	SimParams p;
	LookParams look_params;
	int first = 0, last = 119, step = 1;
	std::vector<std::pair<std::string, View>> outputs;
	bool hardware = false;
	const std::map<std::string, View> views = { { "result", View::Result }, { "velocity", View::Velocity }, { "pressure", View::Pressure }, { "heat", View::Heat } };
	std::map<std::string, int*> ints = { { "width", &p.width }, { "height", &p.height },	   { "rate", &p.rate }, { "scale", &p.scale },
										 { "first", &first },	{ "last", &last },		   { "step", &step },	{ "substeps", &p.substeps } };
	std::map<std::string, double*> numbers = { { "cell", &p.cell },			{ "preroll", &p.preroll },	 { "buoyancy", &p.buoyancy },
											   { "cooling", &p.cooling },	{ "x", &p.source.x },		 { "y", &p.source.y },
											   { "size", &p.source.size },	{ "blur", &p.source.blur },	 { "heat", &p.source.heat },
											   { "smoke", &p.source.smoke }, { "fade", &p.fade }, { "texel", &p.texel }, { "density", &look_params.density } };
	if (argc < 2) return fail(L"使い方：fluidcli 出力先のフォルダー [名前=値 …]");
	for (int i = 2; i < argc; i++) {
		const std::string arg = argv[i];
		const size_t at = arg.find('=');
		const std::string name = arg.substr(0, at), value = at == std::string::npos ? "" : arg.substr(at + 1);
		if (ints.count(name)) *ints[name] = std::atoi(value.c_str());
		else if (numbers.count(name)) *numbers[name] = std::atof(value.c_str());
		else if (name == "view") {
			std::stringstream names(value);
			for (std::string v; std::getline(names, v, ',');)
				if (views.count(v)) outputs.push_back({ v, views.at(v) });
		}
		else if (name == "gpu") hardware = value == "1";
		else return fail(L"分からない引数がある");
	}
	if (outputs.empty()) return fail(L"view に result、velocity、pressure、heat のどれかを書いてください");

	ComPtr<ID3D11Device> d3d;
	const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
	HRESULT hr = D3D11CreateDevice(nullptr, hardware ? D3D_DRIVER_TYPE_HARDWARE : D3D_DRIVER_TYPE_WARP, nullptr, 0, &level, 1, D3D11_SDK_VERSION, &d3d, nullptr, nullptr);
	if (FAILED(hr)) return fail(hr_text(L"D3D11CreateDevice", hr));
	Device device;
	std::wstring error;
	if (!device.attach(d3d.Get(), error)) return fail(error);
	const StateScope scope(device);
	Device::Texture target;
	const UINT w = static_cast<UINT>(p.width), h = static_cast<UINT>(p.height);
	if (!device.create_texture(w, h, DXGI_FORMAT_R16G16B16A16_FLOAT, target, error)) return fail(error);

	Simulation simulation;
	Look look;
	double sum = 0.0;
	int measured = 0;
	for (int frame = first; frame <= last; frame += step) {
		if (!simulation.advance(device, p, frame, error)) return fail(error);
		for (const double ms : simulation.take_times()) sum += ms, measured++;
		for (const auto& [name, view] : outputs) {
			if (!look.draw(device, simulation.solver(), simulation.state(), view, look_params, target.texture.Get(), error)) return fail(error);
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
			if (!stbi_write_png(path.c_str(), p.width, p.height, 4, bytes.data(), p.width * 4)) return fail(L"PNGを書けない（フォルダーがあるか確かめてください）");
		}
	}
	if (measured) std::printf("1フレームの計算：平均 %.2f ms（%d フレーム）\n", sum / measured, measured);
	return 0;
}

cmake_minimum_required(VERSION 3.21)
project(Fluid2D LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 公開名（仮）：ファイル名に使う英字と、画面とログに出す名前
# 効果の名前「流体」「流体化」は、公開名が決まっても変えない（docs/04）
set(F2D_PRODUCT "Fluid2D")
set(F2D_PRODUCT_TITLE "Fluid2D")
# 版は aviutl2.toml の version に書く（ほかの場所には書かない）
file(STRINGS aviutl2.toml F2D_TOML_VERSION REGEX "^version = \"")
string(REGEX REPLACE "^version = \"([^\"]+)\".*" "\\1" F2D_TOML_VERSION "${F2D_TOML_VERSION}")
set(F2D_VERSION "${F2D_TOML_VERSION}" CACHE STRING "プラグインの版（aviutl2-cli の AU2_PROJECT_VERSION を渡す）")
option(F2D_BUILD_PLUGIN "AviUtl2 プラグインを作る（Windows のみ）" ${WIN32})
option(F2D_BUILD_TESTS "テストを作る" ON)
option(F2D_FAKE_SHADERS "fxc なしで中身のないシェーダーを入れる（コンパイル確認専用。動かない）" OFF)

if(MSVC)
	set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
	add_compile_options(/utf-8 /W4 /permissive- /EHsc /MP)
	add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
	add_compile_options(-Wall -Wextra)
endif()
if(MINGW)
	add_link_options(-static)
endif()

set(F2D_GENERATED ${CMAKE_BINARY_DIR}/generated)
configure_file(src/plugin/version.h.in ${F2D_GENERATED}/f2d_version.h @ONLY)

#----------------------------------------------------------------------
# core：OSにもGPUにも依存しない部分
add_library(f2dcore STATIC
	src/core/alias.cpp
	src/core/emission.cpp
	src/core/grid.cpp
	src/core/half.cpp
	src/core/motion.cpp
	src/core/obstacles.cpp
	src/core/past.cpp
	src/core/record.cpp
	src/core/share.cpp
	src/core/sheet.cpp
	src/core/stepping.cpp
)
target_include_directories(f2dcore PUBLIC src)

#----------------------------------------------------------------------
# sim：D3D11 の計算シェーダー。AviUtl2 には依存しない
if(WIN32)
	set(F2D_SHADERS
		advect_heat_cs
		advect_smoke_cs
		advect_tint_cs
		advect_velocity_cs
		advect_velocity_fine_cs
		advect_warp_cs
		bleed_cs
		blur_cs
		correct_heat_cs
		correct_velocity_cs
		cover_cs
		divergence_cs
		eddy_cs
		emit_cs
		fingerprint_cs
		force_cs
		gentle_cs
		glow_cs
		halve_cs
		home_cs
		ink_cs
		light_cs
		mg_coarse_cs
		mg_prolong_cs
		mg_restrict_cs
		mg_smooth_cs
		project_cs
		resample_cs
		shape_cs
		sheet_cs
		smoke_cs
		solid_flow_cs
		solid_open_cs
		view_cs
	)
	# 障害物があるときに使う物も作る（F2D_SOLID を付けて、名前の終わりを _solid_cs にする）
	set(F2D_SOLID_SHADERS
		advect_heat
		advect_smoke
		advect_tint
		advect_velocity
		advect_velocity_fine
		advect_warp
		blur
		correct_heat
		correct_velocity
		divergence
		force
		ink
		project
		smoke
		view
	)
	# 障害物があるときの圧力の計算。いちばん細かい段の物（_solid_cs）と、粗い段の物（_split_cs）を作る
	set(F2D_SPLIT_SHADERS
		mg_coarse
		mg_group
		mg_link
		mg_part
		mg_prolong
		mg_restrict
		mg_smooth
	)
	set(F2D_SHADER_DIR ${F2D_GENERATED}/shaders)
	file(MAKE_DIRECTORY ${F2D_SHADER_DIR})

	if(NOT F2D_FAKE_SHADERS AND NOT FXC)
		file(GLOB _fxc_candidates "C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64/fxc.exe")
		if(_fxc_candidates)
			list(SORT _fxc_candidates)
			list(REVERSE _fxc_candidates)
			list(GET _fxc_candidates 0 _fxc_latest)
		endif()
		find_program(FXC NAMES fxc fxc.exe HINTS ENV WindowsSdkVerBinPath PATH_SUFFIXES x64)
		if(NOT FXC AND _fxc_latest)
			set(FXC ${_fxc_latest} CACHE FILEPATH "fxc" FORCE)
		endif()
		if(NOT FXC)
			message(FATAL_ERROR "fxc.exe が見つかりません（Windows SDK が必要）。-DFXC=... で指定してください")
		endif()
		message(STATUS "fxc: ${FXC}")
	endif()

	set(F2D_SHADER_HEADERS)
	file(GLOB F2D_SHADER_INCLUDES CONFIGURE_DEPENDS ${CMAKE_SOURCE_DIR}/src/shaders/*.hlsli ${CMAKE_SOURCE_DIR}/src/shaders/advect_smoke_cs.hlsl)
	# file のシェーダーから、変数 g_name のヘッダー name.h を作る。残りの引数は fxc に渡す
	# /Gis は、ドライバーに計算の順番を変えさせない。付けないと、計算し直したときに、最後の桁が変わることがある（docs/05 #32）
	function(f2d_add_shader file name)
		set(src ${CMAKE_SOURCE_DIR}/src/shaders/${file}.hlsl)
		set(out ${F2D_SHADER_DIR}/${name}.h)
		if(F2D_FAKE_SHADERS)
			file(WRITE ${out} "#pragma once\nconst BYTE g_${name}[] = { 0 };\n")
		else()
			add_custom_command(
				OUTPUT ${out}
				COMMAND ${FXC} /nologo /T cs_5_0 /E csmain /O3 /Gis /WX ${ARGN} /I ${CMAKE_SOURCE_DIR}/src/shaders /Vn g_${name} /Fh ${out} ${src}
				DEPENDS ${src} ${F2D_SHADER_INCLUDES}
				COMMENT "fxc ${name}"
				VERBATIM)
		endif()
		set(F2D_SHADER_HEADERS ${F2D_SHADER_HEADERS} ${out} PARENT_SCOPE)
	endfunction()
	foreach(name ${F2D_SHADERS})
		f2d_add_shader(${name} ${name})
	endforeach()
	f2d_add_shader(fingerprint_cs fingerprint_things_cs /D F2D_THINGS)
	f2d_add_shader(blur_cs blur_flow_cs /D F2D_FLOW)
	f2d_add_shader(gentle_cs gentle_across_cs /D F2D_ACROSS)
	f2d_add_shader(glow_cs glow_bright_cs /D F2D_BRIGHT)
	f2d_add_shader(glow_cs glow_last_cs /D F2D_LAST)
	f2d_add_shader(force_cs force_map_cs /D F2D_MELT /D F2D_MAP)
	f2d_add_shader(force_cs force_map_solid_cs /D F2D_MELT /D F2D_MAP /D F2D_SOLID)
	f2d_add_shader(force_cs force_melt_cs /D F2D_MELT)
	f2d_add_shader(force_cs force_melt_solid_cs /D F2D_MELT /D F2D_SOLID)
	f2d_add_shader(ink_cs paint_cs /D F2D_PAINT)
	f2d_add_shader(ink_cs paint_solid_cs /D F2D_PAINT /D F2D_SOLID)
	f2d_add_shader(sheet_cs sheet_dye_cs /D F2D_DYE)
	f2d_add_shader(sheet_cs sheet_dye_solid_cs /D F2D_DYE /D F2D_SOLID)
	f2d_add_shader(project_cs project_fine_cs /D F2D_FINE)
	f2d_add_shader(project_cs project_fine_solid_cs /D F2D_FINE /D F2D_SOLID)
	foreach(name ${F2D_SOLID_SHADERS})
		f2d_add_shader(${name}_cs ${name}_solid_cs /D F2D_SOLID)
	endforeach()
	foreach(name ${F2D_SPLIT_SHADERS})
		f2d_add_shader(${name}_cs ${name}_solid_cs /D F2D_SOLID)
		f2d_add_shader(${name}_cs ${name}_split_cs /D F2D_SOLID /D F2D_SPLIT)
	endforeach()

	add_library(f2dsim STATIC
		src/sim/canvas.cpp
		src/sim/device.cpp
		src/sim/fingerprint.cpp
		src/sim/gpu_clock.cpp
		src/sim/look.cpp
		src/sim/multigrid.cpp
		src/sim/pictures.cpp
		src/sim/pool.cpp
		src/sim/readback.cpp
		src/sim/shape.cpp
		src/sim/simulation.cpp
		src/sim/solver.cpp
		src/sim/state_check.cpp
		${F2D_SHADER_HEADERS}
	)
	target_include_directories(f2dsim PUBLIC src PRIVATE ${F2D_GENERATED})
	target_compile_definitions(f2dsim PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
	target_link_libraries(f2dsim PUBLIC f2dcore)
endif()

#----------------------------------------------------------------------
# プラグイン（.aux2 = DLL）
if(F2D_BUILD_PLUGIN)
	add_library(f2dplugin SHARED
		src/plugin/anchors.cpp
		src/plugin/buttons.cpp
		src/plugin/cloth.cpp
		src/plugin/fluid_object.cpp
		src/plugin/fluidize.cpp
		src/plugin/groups.cpp
		src/plugin/history.cpp
		src/plugin/host.cpp
		src/plugin/instance.cpp
		src/plugin/items.cpp
		src/plugin/layers.cpp
		src/plugin/log.cpp
		src/plugin/main.cpp
		src/plugin/message_window.cpp
		src/plugin/overlay.cpp
		src/plugin/precompute.cpp
		src/plugin/presets.cpp
		src/plugin/redraw.cpp
	)
	set_target_properties(f2dplugin PROPERTIES OUTPUT_NAME ${F2D_PRODUCT} PREFIX "")
	target_include_directories(f2dplugin PRIVATE src ${F2D_GENERATED})
	# SDKのヘッダーの警告は出さない
	target_include_directories(f2dplugin SYSTEM PRIVATE third_party/aviutl2_sdk)
	target_link_libraries(f2dplugin PRIVATE f2dsim dxgi gdi32 user32)
endif()

#----------------------------------------------------------------------
# AviUtl2 なしで連番のPNGを作る道具
if(WIN32 AND F2D_BUILD_TESTS AND NOT F2D_FAKE_SHADERS)
	add_executable(fluidcli tools/fluidcli/main.cpp)
	target_include_directories(fluidcli SYSTEM PRIVATE third_party/stb)
	target_link_libraries(fluidcli PRIVATE f2dsim d3d11)
endif()

#----------------------------------------------------------------------
# テスト
if(F2D_BUILD_TESTS)
	enable_testing()
	add_subdirectory(tests)
endif()

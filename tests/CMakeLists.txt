# core の単体テスト
add_executable(f2d_core_tests core_tests.cpp)
target_link_libraries(f2d_core_tests PRIVATE f2dcore)
add_test(NAME core COMMAND f2d_core_tests)

# 設定項目の定義の検査（Windows 以外では windows.h の代わりを使う）
add_executable(f2d_items_check
	items_check.cpp
	${CMAKE_SOURCE_DIR}/src/plugin/buttons.cpp
	${CMAKE_SOURCE_DIR}/src/plugin/items.cpp
	${CMAKE_SOURCE_DIR}/src/plugin/log.cpp
)
target_include_directories(f2d_items_check PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/plugin ${F2D_GENERATED})
target_include_directories(f2d_items_check SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/third_party/aviutl2_sdk)
target_compile_definitions(f2d_items_check PRIVATE F2D_DIAG=1)
if(NOT WIN32)
	target_include_directories(f2d_items_check SYSTEM BEFORE PRIVATE shim)
endif()
add_test(NAME items COMMAND f2d_items_check)

# 項目の定義と docs/02_設定項目.md の表が合っているか
find_package(Python3 COMPONENTS Interpreter)
if(Python3_FOUND)
	add_test(NAME items_doc COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/check_items_doc.py $<TARGET_FILE:f2d_items_check> ${CMAKE_SOURCE_DIR}/docs/02_設定項目.md)
endif()

if(WIN32 AND NOT F2D_FAKE_SHADERS)
	# 計算シェーダー（ソフトウェアのGPU = WARP で動かす）
	add_executable(f2d_gpu_tests gpu_tests.cpp)
	target_link_libraries(f2d_gpu_tests PRIVATE f2dsim d3d11 dxgi)
	add_test(NAME gpu COMMAND f2d_gpu_tests)

	# 偽の本体でプラグインを読み込み、登録・描画・診断まで落ちずに動くかを見る
	if(F2D_BUILD_PLUGIN)
		add_executable(f2d_smoke smoke.cpp)
		target_include_directories(f2d_smoke PRIVATE ${CMAKE_SOURCE_DIR}/src ${CMAKE_SOURCE_DIR}/src/plugin)
		target_include_directories(f2d_smoke SYSTEM PRIVATE ${CMAKE_SOURCE_DIR}/third_party/aviutl2_sdk)
		target_compile_definitions(f2d_smoke PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
		target_link_libraries(f2d_smoke PRIVATE f2dcore d3d11 dxgi)
		if(MINGW)
			target_link_options(f2d_smoke PRIVATE -municode)
		endif()
		add_test(NAME smoke COMMAND f2d_smoke $<TARGET_FILE:f2dplugin>)
	endif()
endif()

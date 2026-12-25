cmake_minimum_required(VERSION 3.21)

# Script and DLL Lag Recorder for Fallout New Vegas 1.4.0.525: a 32-bit xNVSE plugin. It needs no xNVSE sources:
# build with Visual Studio 2022 (Win32).
project(ScriptLagRecorderNV VERSION 1.0.0 LANGUAGES CXX)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 4)
	message(FATAL_ERROR "New Vegas is 32-bit: configure with -A Win32 (cmake --preset vs2022-win32)")
endif()
if("${PROJECT_SOURCE_DIR}" STREQUAL "${PROJECT_BINARY_DIR}")
	message(FATAL_ERROR "in-source builds are not allowed")
endif()

# static C runtime (players need no Visual C++ redistributable)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

set(IMGUI lib/imgui)
add_library(ScriptLagRecorder SHARED
	src/Common.h src/Data.h src/NVSE.h src/DllTime.h src/Lang.h src/StackSampler.h
	src/Main.cpp src/Game.cpp src/Log.cpp src/Scripts.cpp src/Item.cpp src/DllTime.cpp src/StackSampler.cpp src/ModNames.cpp
	src/Report.cpp src/Lang.cpp src/Page.cpp src/Overlay.cpp src/Detour.cpp
	${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp ${IMGUI}/imgui_widgets.cpp
	${IMGUI}/backends/imgui_impl_dx9.cpp ${IMGUI}/backends/imgui_impl_win32.cpp)
target_include_directories(ScriptLagRecorder PRIVATE src ${IMGUI} ${IMGUI}/backends)
target_compile_features(ScriptLagRecorder PRIVATE cxx_std_23)
target_compile_options(ScriptLagRecorder PRIVATE /EHsc /MP /utf-8 /permissive- /Zc:preprocessor $<$<CONFIG:Release>:/Zi>)
target_compile_definitions(ScriptLagRecorder PRIVATE UNICODE _UNICODE _CRT_SECURE_NO_WARNINGS)
target_link_options(ScriptLagRecorder PRIVATE $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF> /SAFESEH:NO)
target_link_libraries(ScriptLagRecorder PRIVATE d3d9 dinput8 dxguid psapi shell32 ole32 user32 imm32 dwmapi)
set_target_properties(ScriptLagRecorder PROPERTIES OUTPUT_NAME "ScriptLagRecorder")

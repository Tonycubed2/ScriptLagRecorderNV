#pragma once
// Script and DLL Lag Recorder for Fallout New Vegas 1.4.0.525 (xNVSE), 32-bit. No xNVSE sources are needed: the few
// parts of its plugin API used here are in NVSE.h, the game addresses in Game.cpp (each one checked against
// FalloutNV.exe 1.4.0.525 and xNVSE's own sources).

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <vector>

using namespace std::literals;

namespace Log
{
	void Open();
	void Write(int a_level, const std::string& a_text);  // 0 info, 1 warning, 2 error
}

namespace logger
{
	template <class... A>
	void info(std::format_string<A...> a_fmt, A&&... a_args) { Log::Write(0, std::format(a_fmt, std::forward<A>(a_args)...)); }
	template <class... A>
	void warn(std::format_string<A...> a_fmt, A&&... a_args) { Log::Write(1, std::format(a_fmt, std::forward<A>(a_args)...)); }
	template <class... A>
	void error(std::format_string<A...> a_fmt, A&&... a_args) { Log::Write(2, std::format(a_fmt, std::forward<A>(a_args)...)); }
}

// The game (Game.cpp)
namespace Game
{
	const volatile std::uint32_t* FrameCounter();  // counts the frames (xNVSE's main loop message)
	bool                          Paused();        // a menu is open (the Pip-Boy, the pause menu, the console) or our window
	bool                          InGame();        // a save is loaded
	std::filesystem::path         DataFolder();    // Data
	std::filesystem::path         PluginsFolder(); // Data\NVSE\Plugins
	std::filesystem::path         MyGames();       // Documents\My Games\FalloutNV
	std::string                   PluginName(std::uint8_t a_index);   // the plugin with this load order index
	std::string                   FormName(const void* a_form);       // a form's name (TESFullName), "" when it has none
	std::uint32_t                 FormID(const void* a_form);
	const void*                   BaseOf(const void* a_ref);          // a reference's base object
	bool                          Console(const std::string& a_line);  // main thread
	void                          AddTask(std::function<void()> a_task);  // runs on the main thread next frame
}

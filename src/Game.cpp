// The game: addresses of Fallout New Vegas 1.4.0.525 (the Steam and GOG game are the same code), each checked in
// FalloutNV.exe and against xNVSE's sources:
//   0x011C3F2C  DataHandler*        (GameData.cpp) - modList at +0x210: loadedModCount +0x218, loadedMods[0xFF] +0x21C;
//                                    ModInfo name[0x104] at +0x20
//   0x011D8A80  InterfaceManager*   (GameUI.cpp)   - activeMenu at +0x0D0 (a menu is open: Pip-Boy, a container...)
//   0x011DAAC0  the start/pause menu (Hooks_Gameplay.cpp IsGamePaused)
//   0x011DEA2E  the console is open (Hooks_Gameplay.cpp kConsoleOpenGlobalAddr)
//   0x00EC43FB  __RTDynamicCast; type descriptors TESForm 0x01183028, TESFullName 0x01183158 (GameRTTI_1_4_0_525.inc;
//                                    the names .?AVTESForm@@ and .?AVTESFullName@@ were read at those addresses)
//   TESObjectREFR::baseForm at +0x20 (GameObjects.h), TESForm refID at +0x0C, type byte at +0x04

#include "Data.h"
#include "NVSE.h"

#include <ShlObj.h>

namespace
{
	std::atomic<std::uint32_t>        g_frames{ 0 };
	std::atomic<bool>                 g_inGame{ false };
	nvse::NVSEConsoleInterface*       g_console = nullptr;
	std::mutex                        g_taskLock;
	std::vector<std::function<void()>> g_tasks;

	using DynamicCastFn = void*(__cdecl*)(void*, std::uint32_t, const void*, const void*, std::uint32_t);
	const auto kDynamicCast = reinterpret_cast<DynamicCastFn>(0x00EC43FB);
	const void* const kRttiForm = reinterpret_cast<const void*>(0x01183028);
	const void* const kRttiFullName = reinterpret_cast<const void*>(0x01183158);

	std::uintptr_t ReadPtr(std::uintptr_t a_at)
	{
		__try {
			return *reinterpret_cast<const std::uintptr_t*>(a_at);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return 0;
		}
	}

	const char* FullNameOf(const void* a_form)
	{
		__try {
			auto* full = static_cast<const std::uint8_t*>(kDynamicCast(const_cast<void*>(a_form), 0, kRttiForm, kRttiFullName, 0));
			if (!full) return nullptr;
			const char* text = *reinterpret_cast<const char* const*>(full + 4);  // TESFullName: vtable, then String name
			if (text && text[0]) {
				volatile char c = text[0];  // readable
				(void)c;
			}
			return text;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return nullptr;
		}
	}

	bool CopyText(const char* a_text, char* a_out, std::size_t a_size)
	{
		__try {
			std::size_t n = 0;
			for (; a_text[n] && n + 1 < a_size; ++n) a_out[n] = a_text[n];
			a_out[n] = 0;
			return true;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			a_out[0] = 0;
			return false;
		}
	}

	// the game's text is in the Windows code page (1252 for English): to UTF-8 for ImGui and the report
	std::string Utf8(const char* a_text)
	{
		const int wn = MultiByteToWideChar(CP_ACP, 0, a_text, -1, nullptr, 0);
		if (wn <= 1) return {};
		std::wstring w(static_cast<std::size_t>(wn), L'\0');
		MultiByteToWideChar(CP_ACP, 0, a_text, -1, w.data(), wn);
		const int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
		std::string out(static_cast<std::size_t>(n), '\0');
		WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, out.data(), n, nullptr, nullptr);
		out.resize(static_cast<std::size_t>(n > 0 ? n - 1 : 0));
		return out;
	}
}

namespace GameInternal
{
	void SetConsole(nvse::NVSEConsoleInterface* a_console) { g_console = a_console; }
	void SetInGame(bool a_inGame) { g_inGame = a_inGame; }

	void OnFrame()
	{
		++g_frames;
		std::vector<std::function<void()>> run;
		{
			std::scoped_lock l(g_taskLock);
			run.swap(g_tasks);
		}
		for (auto& task : run) {
			try {
				task();
			} catch (...) {
				logger::error("a main thread task failed");
			}
		}
	}
}

namespace Game
{
	const volatile std::uint32_t* FrameCounter() { return reinterpret_cast<const volatile std::uint32_t*>(&g_frames); }

	bool Paused()
	{
		if (Overlay::IsOpen()) return true;
		if (ReadPtr(0x011DAAC0)) return true;                                   // start / pause menu
		if (static_cast<std::uint8_t>(ReadPtr(0x011DEA2E) & 0xFF)) return true;  // console
		const auto im = ReadPtr(0x011D8A80);
		return im && ReadPtr(im + 0xD0) != 0;                                     // any other menu
	}

	bool InGame() { return g_inGame; }

	std::filesystem::path DataFolder() { return std::filesystem::current_path() / "Data"; }
	std::filesystem::path PluginsFolder() { return DataFolder() / "NVSE" / "Plugins"; }

	std::filesystem::path MyGames()
	{
		wchar_t docs[MAX_PATH]{};
		if (FAILED(SHGetFolderPathW(nullptr, CSIDL_MYDOCUMENTS | CSIDL_FLAG_CREATE, nullptr, SHGFP_TYPE_CURRENT, docs))) return {};
		return std::filesystem::path(docs) / L"My Games" / L"FalloutNV";
	}

	std::string PluginName(std::uint8_t a_index)
	{
		if (a_index == 0xFF) return tr("made in the game");
		const auto dh = ReadPtr(0x011C3F2C);
		if (!dh) return "?";
		const auto count = ReadPtr(dh + 0x218);
		if (a_index >= count || count > 0xFF) return std::format("plugin {:02X}", a_index);
		const auto mod = ReadPtr(dh + 0x21C + 4u * a_index);
		if (!mod) return std::format("plugin {:02X}", a_index);
		char name[0x104]{};
		CopyText(reinterpret_cast<const char*>(mod + 0x20), name, sizeof(name));
		return name[0] ? Utf8(name) : std::format("plugin {:02X}", a_index);
	}

	std::string FormName(const void* a_form)
	{
		if (!a_form) return {};
		const char* text = FullNameOf(a_form);
		if (!text) return {};
		char buf[256]{};
		CopyText(text, buf, sizeof(buf));
		return Utf8(buf);
	}

	std::uint32_t FormID(const void* a_form) { return a_form ? static_cast<std::uint32_t>(ReadPtr(reinterpret_cast<std::uintptr_t>(a_form) + 0x0C)) : 0; }
	const void*   BaseOf(const void* a_ref) { return a_ref ? reinterpret_cast<const void*>(ReadPtr(reinterpret_cast<std::uintptr_t>(a_ref) + 0x20)) : nullptr; }

	bool Console(const std::string& a_line)
	{
		if (!g_console) return false;
		const bool ok = g_console->version >= 3 && g_console->RunScriptLine2 ? g_console->RunScriptLine2(a_line.c_str(), nullptr, true)
		                                                                     : g_console->RunScriptLine(a_line.c_str(), nullptr);
		logger::info("console{}: {}", ok ? "" : " (failed)", a_line);
		return ok;
	}

	void AddTask(std::function<void()> a_task)
	{
		std::scoped_lock l(g_taskLock);
		g_tasks.push_back(std::move(a_task));
	}
}

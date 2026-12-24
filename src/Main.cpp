// Script and DLL Lag Recorder for Fallout New Vegas (xNVSE), version 1. Ported from the Skyrim and Fallout 4 versions.
// Records which scripts take the frame's time, and which DLL the game's main thread is busy in. It only reads: it
// changes nothing in the game's scripts.
//
// The window: the "Lag Recorder" item (ScriptLagRecorder.esp, in Pip-Boy > Items > Aid) opens it when used; it is
// never used up (Item.cpp). A hotkey can be set in the window too.
//
// Files: Documents\My Games\FalloutNV\NVSE\ScriptLagRecorder (reports and tables), ...\NVSE\ScriptLagRecorder.log

#include "Data.h"

#include <psapi.h>
#include "NVSE.h"

namespace GameInternal
{
	void SetConsole(nvse::NVSEConsoleInterface* a_console);
	void SetInGame(bool a_inGame);
	void OnFrame();
}

namespace
{
	using Clock = std::chrono::steady_clock;

	constexpr const char*   kPlugin = "ScriptLagRecorder.esp";
	constexpr std::uint32_t kItemID = 0x000800;  // the Lag Recorder (ALCH) in ScriptLagRecorder.esp

	nvse::PluginHandle            g_handle = nvse::kPluginHandle_Invalid;
	nvse::NVSEMessagingInterface* g_messaging = nullptr;
	std::string                   g_game;

	std::atomic<bool> g_on{ true }, g_wantReport{ false }, g_wantRestart{ false }, g_working{ false }, g_started{ false };
	std::atomic<int>  g_hotkey{ 0 };
	std::filesystem::path g_folder;
	std::string           g_session;

	std::mutex                g_pageLock;
	std::vector<Row>          g_rows;
	std::vector<DllRow>       g_dllRows;
	DllTime::Data             g_dllSums;
	double                    g_rowMinutes = 0.0, g_rowMsPerFrame = 0.0;
	std::string               g_report, g_reportPath;
	std::atomic<std::int64_t> g_pageSeen{ 0 };

	std::string Stamp(bool a_file)
	{
		SYSTEMTIME t{};
		GetLocalTime(&t);
		return a_file ? std::format("{:04}-{:02}-{:02} {:02}-{:02}-{:02}", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond)
		              : std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
	}

	std::filesystem::path IniPath() { return Game::PluginsFolder() / "ScriptLagRecorder.ini"; }

	void LoadIni()
	{
		std::ifstream in(IniPath());
		for (std::string line; std::getline(in, line);) {
			while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
			if (line.starts_with("Record=")) g_on = line.substr(7, 1) != "0";
			if (line.starts_with("DllTime=")) DllTime::SetOn(line.substr(8, 1) != "0");
			if (line.starts_with("Hotkey=")) g_hotkey = std::atoi(line.c_str() + 7);
			if (line.starts_with("Language=")) Lang::Set(line.substr(9));
		}
	}

	void SaveIni()
	{
		std::ofstream out(IniPath(), std::ios::trunc);
		out << "; Script and DLL Lag Recorder. 1: record while playing, 0: off (also in the window)\nRecord=" << (g_on ? 1 : 0) << "\nDllTime=" << (DllTime::IsOn() ? 1 : 0)
		    << "\n; The key that opens the window, as a Windows key code (0: none, the Lag Recorder item only). Set it in the window.\nHotkey=" << g_hotkey.load()
		    << "\n; Language: en, or the name of a file in Data\\NVSE\\Plugins\\ScriptLagRecorder\\lang without .txt (ru for ru.txt). Also in the window.\nLanguage="
		    << Lang::Current() << "\n";
	}

	std::string Csv(const Snapshot& a_data)
	{
		std::vector<std::pair<std::uint32_t, const ScriptTotal*>> rows;
		for (const auto& [id, t] : a_data.scripts) {
			if (t.runs) rows.emplace_back(id, &t);
		}
		std::ranges::sort(rows, [](const auto& a, const auto& b) { return a.second->ms > b.second->ms; });
		std::string out = "script,plugin,what,runs,frames,total_ms,ms_per_frame,worst_run_ms,worst_frame_ms\n";
		const double frames = static_cast<double>((std::max)(std::uint64_t{ 1 }, a_data.frames));
		for (const auto& [id, t] : rows) {
			out += std::format("{:08X},\"{}\",\"{}\",{},{},{:.2f},{:.4f},{:.3f},{:.3f}\n", id, t->plugin, t->what, t->runs, t->frames, t->ms, t->ms / frames, t->worstMs,
				t->worstFrameMs);
		}
		return out;
	}

	std::string MakeReport(const std::filesystem::path& a_file)
	{
		const auto text = Report::Text(Scripts::Copy(), DllTime::Get(), Stamp(false), g_game);
		std::ofstream(a_file, std::ios::trunc | std::ios::binary) << text;
		return text;
	}

	// keeps the newest 20 recordings
	void DropOld()
	{
		std::set<std::string> sessions;
		std::error_code       ec;
		for (const auto& e : std::filesystem::directory_iterator(g_folder, ec)) {
			const auto name = e.path().filename().string();
			if (name.size() > 16 && name[8] == '_' && name[15] == '_' && name.find_first_not_of("0123456789_") >= 16) sessions.insert(name.substr(0, 15));
		}
		while (sessions.size() > 20) {
			for (const char* what : { "_scripts.csv", "_spikes.csv", "_dlls.csv", "_report.txt" }) {
				std::filesystem::remove(g_folder / (*sessions.begin() + what), ec);
			}
			sessions.erase(sessions.begin());
		}
	}

	void SaveTables()
	{
		static bool begun = false;
		if (!begun) {
			begun = true;
			DropOld();
		}
		const auto path = [&](const char* a_what) { return g_folder / (g_session + "_" + a_what + ".csv"); };
		const auto data = Scripts::Copy();
		std::ofstream(path("scripts"), std::ios::trunc) << Csv(data);
		std::string text = "time,all_scripts_ms,biggest_ms,biggest_script\n";
		for (const auto& s : data.spikes) text += std::format("{},{:.2f},{:.2f},\"{}\"\n", s.time, s.ms, s.scriptMs, s.script);
		std::ofstream(path("spikes"), std::ios::trunc) << text;
		const auto dlls = DllTime::Get();
		text = "dll,mod,work_looks,windows_driver_looks,waiting_looks,through_looks,stutters,stutter_ms\n";
		for (const auto& u : dlls.uses) text += std::format("{},\"{}\",{},{},{},{},{},{:.0f}\n", u.dll, u.mod, u.own, u.calls, u.waiting, u.through, u.stutters, u.stutterMs);
		std::ofstream(path("dlls"), std::ios::trunc) << text;
	}

	// everything slow (files, words, finding mods) happens on this thread, never on the game's
	void Work()
	{
		Clock::time_point tables = Clock::now(), report = tables, rows{};
		while (true) {
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
			const auto now = Clock::now();
			try {
				if (g_wantRestart.exchange(false)) {
					Scripts::Restart();
					DllTime::Restart();
					rows = {};
				}
				if (g_wantReport.exchange(false)) {
					const auto file = g_folder / ("Report " + Stamp(true) + ".txt");
					auto       text = MakeReport(file);
					{
						std::scoped_lock l(g_pageLock);
						g_report = std::move(text);
						g_reportPath = file.string();
					}
					g_working = false;
					logger::info("Report written");
				}
				const auto seen = Clock::time_point(Clock::duration(g_pageSeen.load()));
				if (now - seen < std::chrono::seconds(1) && now - rows > std::chrono::seconds(2)) {
					rows = now;
					const auto data = Scripts::Copy();
					auto       list = Report::Rows(data, 12);
					auto       sums = DllTime::Get();
					auto       dlls = Report::DllRows(sums, 12);
					std::scoped_lock l(g_pageLock);
					g_rows = std::move(list);
					g_dllRows = std::move(dlls);
					g_dllSums = std::move(sums);
					g_rowMinutes = data.secs / 60;
					g_rowMsPerFrame = data.frames ? data.scriptMs / static_cast<double>(data.frames) : 0.0;
				}
				if (now - tables > std::chrono::seconds(10)) {
					tables = now;
					SaveTables();
					if (now - report > std::chrono::seconds(60)) {
						report = now;
						MakeReport(g_folder / (g_session + "_report.txt"));
					}
				}
			} catch (const std::exception& e) {
				g_working = false;
				logger::error("{}", e.what());
			}
		}
	}

	// ------------------------------------------------------------------------------------------------ the item

	std::atomic<std::uint32_t>     g_itemID{ 0 };

	std::uint32_t FindItemFormID()
	{
		for (int i = 0; i < 0xFF; ++i) {
			const auto name = Game::PluginName(static_cast<std::uint8_t>(i));
			if (_stricmp(name.c_str(), kPlugin) == 0) return (static_cast<std::uint32_t>(i) << 24) | kItemID;
			if (name.starts_with("plugin ") || name == "?") break;
		}
		return 0;
	}

	// exactly one in the player's inventory (given again if it was dropped or sold)
	void GiveItem()
	{
		const auto id = FindItemFormID();
		g_itemID = id;
		Item::SetFormID(id);
		if (!id) {
			logger::warn("{} is not in the load order: no Lag Recorder item (the hotkey still works)", kPlugin);
			return;
		}
		Game::Console(std::format("player.removeitem {:08X} 100 1", id));
		Game::Console(std::format("player.additem {:08X} 1 1", id));
	}

	void Start()
	{
		g_folder = Game::MyGames() / "NVSE" / "ScriptLagRecorder";
		std::error_code ec;
		std::filesystem::create_directories(g_folder, ec);
		SYSTEMTIME t{};
		GetLocalTime(&t);
		g_session = std::format("{:04}{:02}{:02}_{:02}{:02}{:02}", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
		std::thread(Work).detach();
		logger::info("Scripts {}, DLL time {}, hotkey {}; files go to {}", g_on ? "on" : "off", DllTime::IsOn() ? "on" : "off", g_hotkey.load(), g_folder.string());
	}

	// every DLL in the game that is not part of Windows, and loader DLLs in the game folder (dinput8.dll, d3d9.dll and the
	// like replace Windows' own): what other mods may be in the way of the window's mouse, keys or drawing
	void LogDlls()
	{
		HMODULE mods[1024]{};
		DWORD   bytes = 0;
		wchar_t winDir[MAX_PATH]{};
		GetWindowsDirectoryW(winDir, MAX_PATH - 1);
		std::wstring win = winDir;
		for (auto& c : win) c = static_cast<wchar_t>(towlower(c));
		std::string list;
		int         n = 0;
		if (EnumProcessModules(GetCurrentProcess(), mods, sizeof(mods), &bytes)) {
			for (DWORD i = 0; i < bytes / sizeof(HMODULE) && i < 1024; ++i) {
				wchar_t path[MAX_PATH]{};
				if (!GetModuleFileNameW(mods[i], path, MAX_PATH - 1)) continue;
				std::wstring lower = path;
				for (auto& c : lower) c = static_cast<wchar_t>(towlower(c));
				if (lower.starts_with(win)) continue;
				list += (n++ ? ", " : "") + std::filesystem::path(path).filename().string();
			}
		}
		logger::info("{} DLLs loaded that are not part of Windows: {}", n, list);
		wchar_t exe[MAX_PATH]{};
		GetModuleFileNameW(nullptr, exe, MAX_PATH - 1);
		std::string proxies;
		for (const wchar_t* name : { L"dinput8.dll", L"d3d9.dll", L"dxgi.dll", L"d3d11.dll", L"winmm.dll", L"version.dll", L"xinput1_3.dll", L"dsound.dll" }) {
			std::error_code ec;
			if (std::filesystem::exists(std::filesystem::path(exe).parent_path() / name, ec)) proxies += (proxies.empty() ? "" : ", ") + std::filesystem::path(name).string();
		}
		logger::info("Loader DLLs in the game folder: {}", proxies.empty() ? "none" : proxies);
	}

	void OnMessage(nvse::NVSEMessagingInterface::Message* a_msg)
	{
		using M = nvse::NVSEMessagingInterface;
		if (!a_msg) return;
		switch (a_msg->type) {
		case M::kMessage_MainGameLoop:
			GameInternal::OnFrame();
			if (static bool dll = false; !dll && g_started) {
				dll = true;
				if (DllTime::Start()) logger::info("DLL time started on the main thread {}", GetCurrentThreadId());
				else logger::error("The main thread could not be opened: DLL time is not recorded");
			}
			Scripts::OnFrame(g_on && Game::InGame() && !Game::Paused());
			if (static int frames = 0; frames >= 0 && ++frames == 600) {
				frames = -1;
				if (!Overlay::Ready()) logger::warn("The game's Direct3D device is not hooked yet (still looking)");
			}
			break;
		case M::kMessage_DeferredInit:
			LogDlls();
			if (!g_started.exchange(true)) Start();
			break;
		case M::kMessage_PreLoadGame:
		case M::kMessage_ExitToMainMenu:
			GameInternal::SetInGame(false);
			DllTime::SetPlaying(false);
			Overlay::Close();
			break;
		case M::kMessage_PostLoadGame:
			GameInternal::SetInGame(a_msg->data != nullptr);
			DllTime::SetPlaying(a_msg->data != nullptr);
			Game::AddTask(GiveItem);
			break;
		case M::kMessage_NewGame:
			GameInternal::SetInGame(true);
			DllTime::SetPlaying(true);
			Game::AddTask(GiveItem);
			break;
		default:
			break;
		}
	}
}

namespace Recorder
{
	Status GetStatus() { return !Scripts::Hooked() ? Status::kFailed : g_on ? Status::kRecording : Status::kOff; }

	void SetOn(bool a_on)
	{
		g_on = a_on;
		SaveIni();
	}

	void SetDllsOn(bool a_on)
	{
		DllTime::SetOn(a_on);
		SaveIni();
	}

	void SetLanguage(const std::string& a_code)
	{
		Lang::Set(a_code);
		SaveIni();
	}

	void AskReport()
	{
		g_working = true;
		g_wantReport = true;
	}

	void AskRestart() { g_wantRestart = true; }
	bool Working() { return g_working; }

	std::string LastReport(std::string& a_path)
	{
		std::scoped_lock l(g_pageLock);
		a_path = g_reportPath;
		return g_report;
	}

	std::vector<Row> LiveRows(double& a_playMinutes, double& a_msPerFrame)
	{
		std::scoped_lock l(g_pageLock);
		a_playMinutes = g_rowMinutes;
		a_msPerFrame = g_rowMsPerFrame;
		return g_rows;
	}

	std::vector<DllRow> LiveDlls(DllTime::Data& a_sums)
	{
		std::scoped_lock l(g_pageLock);
		a_sums = g_dllSums;
		return g_dllRows;
	}

	void                  PageShown() { g_pageSeen = Clock::now().time_since_epoch().count(); }
	std::filesystem::path Folder() { return g_folder; }
	int                   Hotkey() { return g_hotkey; }

	void SetHotkey(int a_vk)
	{
		g_hotkey = a_vk;
		SaveIni();
		logger::info("Hotkey set to {}", a_vk);
	}
}

extern "C"
{
	__declspec(dllexport) bool NVSEPlugin_Query(const nvse::NVSEInterface* a_nvse, nvse::PluginInfo* a_info)
	{
		a_info->infoVersion = nvse::PluginInfo::kInfoVersion;
		a_info->name = "ScriptLagRecorder";
		a_info->version = kVersion;
		return !a_nvse->isEditor && a_nvse->runtimeVersion == nvse::kRuntime_1_4_0_525;
	}

	__declspec(dllexport) bool NVSEPlugin_Load(const nvse::NVSEInterface* a_nvse)
	{
		Log::Open();
		logger::info("{} {} loading; xNVSE {:08X}, game {:08X}", kName, kVersion, a_nvse->nvseVersion, a_nvse->runtimeVersion);
		if (a_nvse->isEditor) return false;
		g_game = std::format("1.{}.{}.{}", (a_nvse->runtimeVersion >> 24) & 0xFF, (a_nvse->runtimeVersion >> 16) & 0xFF, (a_nvse->runtimeVersion >> 4) & 0xFFF);
		g_handle = a_nvse->GetPluginHandle();
		LoadIni();
		GameInternal::SetConsole(static_cast<nvse::NVSEConsoleInterface*>(a_nvse->QueryInterface(nvse::kInterface_Console)));
		g_messaging = static_cast<nvse::NVSEMessagingInterface*>(a_nvse->QueryInterface(nvse::kInterface_Messaging));
		if (!g_messaging || g_messaging->interfaceVersion < 4 || !g_messaging->RegisterListener(g_handle, "NVSE", OnMessage)) {
			logger::error("xNVSE's messaging (version 4 or later) is not available: install xNVSE 6 or later");
			return false;
		}
		Scripts::Install();
		Scripts::Restart();
		Overlay::Start();
		Item::Install();
		return true;
	}
}

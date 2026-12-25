#pragma once
// What the recorder has counted, shared between Scripts.cpp (counts), Main.cpp (files), Report.cpp (text) and Page.cpp
// (the window).

#include "Common.h"
#include "DllTime.h"
#include "Lang.h"

inline constexpr int         kVersion = 4;
inline constexpr const char* kName = "Script and DLL Lag Recorder";

// one script (a Script form): every time the game ran it, and how long that took
struct ScriptTotal
{
	std::string   what;            // "quest script of 'Ghost Town Gunfight'", "object script on 'Sunny Smiles'", ...
	std::string   plugin;          // the plugin the script comes from
	std::uint32_t type = 0;        // 0 object, 1 quest, 0x100 effect
	std::uint64_t runs = 0;
	std::uint64_t frames = 0;      // frames in which it ran at least once
	double        ms = 0.0;        // its own time (scripts it called are counted for them)
	double        worstMs = 0.0;   // the longest single run
	double        worstFrameMs = 0.0;  // the most it took in one frame
};

struct Spike
{
	std::string time, script;
	double      ms = 0.0;          // all scripts in that frame
	double      scriptMs = 0.0;    // the biggest one in that frame
};

struct Snapshot
{
	std::unordered_map<std::uint32_t, ScriptTotal> scripts;  // by form id
	std::uint64_t      frames = 0;
	double             secs = 0.0;         // play time recorded (menus and loading screens left out)
	double             scriptMs = 0.0;     // all script time in those frames
	std::uint64_t      slowFrames = 0;     // frames in which scripts took 5 ms or more
	double             worstFrameMs = 0.0;
	std::vector<Spike> spikes;             // the heaviest frames, heaviest first
	std::string        started;
};

struct DllRow
{
	std::string dll, mod;
	double      own = 0.0, calls = 0.0, ms = 0.0, waiting = 0.0, through = 0.0;  // share of the looks in percent; ms of every frame
	std::uint64_t stutters = 0;
	bool          game = false;  // FalloutNV.exe itself
};

struct Row
{
	std::string script, mod, what;
	double      share = 0.0, perMinute = 0.0, msPerFrame = 0.0, worstMs = 0.0;
};

namespace Item
{
	bool Install();             // hooks Actor::EquipItem: using the Lag Recorder item opens the window instead
	void SetFormID(std::uint32_t a_id);
}

namespace Scripts
{
	bool     Install();         // hooks Script::Execute (at load)
	void     OnFrame(bool a_recording);  // main thread, once a frame: the frame's counts go into the totals
	Snapshot Copy();
	void     Restart();
	bool     Hooked();
}

namespace Report
{
	std::string         Text(const Snapshot& a_data, const DllTime::Data& a_dlls, const std::string& a_now, const std::string& a_gameVersion);
	std::vector<DllRow> DllRows(const DllTime::Data& a_dlls, std::size_t a_count);
	std::vector<Row>    Rows(const Snapshot& a_data, std::size_t a_count);
}

namespace Detour
{
	// (Detour.cpp) jump at a_at to a_hook; returns the trampoline that runs the original (chains after another mod's jump)
	void* Install(std::uintptr_t a_at, const std::uint8_t* a_start, std::size_t a_len, void* a_hook, const char* a_what);
}

namespace ModNames
{
	std::string OfDll(void* a_module, const std::string& a_name);  // reads the disk the first time: never on a game thread
	std::string OfPlugin(const std::string& a_plugin);              // the Mod Organizer folder holding it, else the plugin
}

namespace Recorder
{
	enum class Status { kRecording, kOff, kFailed };

	Status                GetStatus();
	void                  SetOn(bool a_on);
	void                  SetDllsOn(bool a_on);
	void                  SetLanguage(const std::string& a_code);
	void                  AskReport();
	void                  AskRestart();
	bool                  Working();
	std::string           LastReport(std::string& a_path);
	std::vector<Row>      LiveRows(double& a_playMinutes, double& a_msPerFrame);
	std::vector<DllRow>   LiveDlls(DllTime::Data& a_sums);
	void                  PageShown();
	std::filesystem::path Folder();
	int                   Hotkey();
	void                  SetHotkey(int a_vk);
}

namespace Page
{
	void Render(bool& a_open);
}

namespace Overlay
{
	bool Start();               // hooks Direct3D 9's Present and DirectInput (at load, before the game makes its device)
	void Open();
	bool IsOpen();
	void Close();
	bool Ready();               // the game's Direct3D device is hooked (the window can be shown)
	void ListenForKey();
	bool Listening();
}

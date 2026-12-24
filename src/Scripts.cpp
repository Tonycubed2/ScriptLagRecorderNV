// Script time (New Vegas). Fallout New Vegas has no Papyrus: its scripts (quest scripts, object scripts on references,
// effect scripts) run inside the frame, one after another, through Script::Execute (0x5AC1E0 in 1.4.0.525; xNVSE's
// kScript_ExecuteFnAddr). Every call is timed. A script's own time leaves out the scripts it starts (those count for
// themselves), so nothing is counted twice. The time a script takes is time the frame waits: in New Vegas slow
// scripts lower the frame rate directly.
//
// The hook: the function's first 6 bytes (push ebp / mov ebp,esp / sub esp,8) are copied into a small piece of code
// that then jumps back into the function; the start of the function jumps to ExecuteHook. When the start does not
// hold those bytes (another mod hooked it first, or another game version), scripts are not recorded and the log says so.

#include "Data.h"

namespace
{
	constexpr std::uintptr_t kExecute = 0x005AC1E0;
	constexpr std::uint8_t   kStart[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08 };
	constexpr double         kSlowFrameMs = 5.0;
	constexpr std::size_t    kKeepSpikes = 40;

	using ExecuteFn = bool(__thiscall*)(void* a_script, void* a_this, void* a_events, void* a_containing, bool a_arg);
	ExecuteFn         g_execute = nullptr;
	DWORD             g_mainThread = 0;
	std::atomic<bool> g_hooked{ false };
	double            g_perMs = 1.0;

	// ---- main thread only
	struct Run
	{
		std::uint32_t id;
		std::int64_t  child;  // ticks of scripts it started
	};
	struct FrameCount
	{
		std::uint64_t runs = 0;
		std::int64_t  ticks = 0;
		std::int64_t  worst = 0;
	};
	Run                                           g_stack[64];
	int                                           g_depth = 0;
	std::unordered_map<std::uint32_t, FrameCount> g_frame;
	std::unordered_map<std::uint32_t, std::uint8_t> g_named;   // ids whose name was looked up
	std::vector<std::pair<std::uint32_t, ScriptTotal>> g_newNames;
	std::chrono::steady_clock::time_point         g_lastFrame{};

	// ---- shared (g_lock)
	std::mutex g_lock;
	Snapshot   g_data;

	// plain reads of the game's memory, kept apart from anything with a destructor (structured exception handling)
	std::uint32_t ReadU32(const void* a_at, std::uint32_t a_offset)
	{
		__try {
			return *reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(a_at) + a_offset);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return 0;
		}
	}
	std::uint16_t ReadU16(const void* a_at, std::uint32_t a_offset)
	{
		__try {
			return *reinterpret_cast<const std::uint16_t*>(static_cast<const std::uint8_t*>(a_at) + a_offset);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return 0xFFFF;
		}
	}
	std::uint8_t ReadU8(const void* a_at, std::uint32_t a_offset)
	{
		__try {
			return *(static_cast<const std::uint8_t*>(a_at) + a_offset);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return 0xFF;
		}
	}

	// Script (xNVSE GameScript.h): refID +0x0C, info.type +0x28 (0 object, 1 quest, 0x100 effect), quest +0x40.
	// A form's type byte is at +4; 0x47 is a quest (TESQuest).
	ScriptTotal Describe(const void* a_script, const void* a_this)
	{
		ScriptTotal t;
		const auto  id = ReadU32(a_script, 0x0C);
		t.type = ReadU16(a_script, 0x28);
		t.plugin = Game::PluginName(static_cast<std::uint8_t>(id >> 24));
		std::string name;
		if (t.type == 1) {
			const auto* quest = reinterpret_cast<const void*>(static_cast<std::uintptr_t>(ReadU32(a_script, 0x40)));
			if (quest && ReadU8(quest, 4) == 0x47) name = Game::FormName(quest);
			t.what = name.empty() ? std::string(tr("quest script")) : tf("quest script of '{}'", name);
		} else if (t.type == 0x100) {
			if (a_this) name = Game::FormName(a_this);
			t.what = name.empty() ? std::string(tr("effect script")) : tf("effect script on '{}'", name);
		} else {
			if (a_this) {
				if (const auto* base = Game::BaseOf(a_this)) name = Game::FormName(base);
			}
			t.what = name.empty() ? std::string(tr("object script")) : tf("object script on '{}'", name);
		}
		return t;
	}

	__declspec(noinline) void Seen(const void* a_script, const void* a_this, std::uint32_t a_id)
	{
		g_named.emplace(a_id, 1);
		try {
			g_newNames.emplace_back(a_id, Describe(a_script, a_this));
		} catch (...) {
		}
	}

	__declspec(noinline) void Count(std::uint32_t a_id, std::int64_t a_self)
	{
		auto& c = g_frame[a_id];
		++c.runs;
		c.ticks += a_self;
		c.worst = (std::max)(c.worst, a_self);
	}

	bool __fastcall ExecuteHook(void* a_script, void*, void* a_this, void* a_events, void* a_containing, bool a_arg)
	{
		if (GetCurrentThreadId() != g_mainThread || g_depth >= 64 || !a_script) {
			return g_execute(a_script, a_this, a_events, a_containing, a_arg);
		}
		const auto id = ReadU32(a_script, 0x0C);
		if (!g_named.contains(id)) Seen(a_script, a_this, id);
		LARGE_INTEGER t0, t1;
		QueryPerformanceCounter(&t0);
		const int me = g_depth++;
		g_stack[me] = { id, 0 };
		const bool result = g_execute(a_script, a_this, a_events, a_containing, a_arg);
		QueryPerformanceCounter(&t1);
		g_depth = me;
		const std::int64_t total = t1.QuadPart - t0.QuadPart;
		Count(id, total - g_stack[me].child);
		if (me > 0) g_stack[me - 1].child += total;
		return result;
	}
}

namespace Scripts
{
	bool Install()
	{
		LARGE_INTEGER f;
		QueryPerformanceFrequency(&f);
		g_perMs = static_cast<double>(f.QuadPart) / 1000.0;
		g_mainThread = GetCurrentThreadId();  // NVSEPlugin_Load runs on the game's main thread
		auto* code = reinterpret_cast<std::uint8_t*>(kExecute);
		if (std::memcmp(code, kStart, sizeof(kStart)) != 0) {
			logger::error("Script::Execute does not start as in 1.4.0.525 (another mod hooked it first?): scripts are not recorded, DLL time is");
			return false;
		}
		auto* back = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
		if (!back) return false;
		std::memcpy(back, kStart, sizeof(kStart));
		back[6] = 0xE9;
		const auto rest = static_cast<std::int32_t>(kExecute + sizeof(kStart) - (reinterpret_cast<std::uintptr_t>(back) + 11));
		std::memcpy(back + 7, &rest, 4);
		g_execute = reinterpret_cast<ExecuteFn>(back);

		DWORD old = 0;
		if (!VirtualProtect(code, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
		const auto jump = static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(&ExecuteHook) - (kExecute + 5));
		code[0] = 0xE9;
		std::memcpy(code + 1, &jump, 4);
		VirtualProtect(code, 5, old, &old);
		FlushInstructionCache(GetCurrentProcess(), code, 5);
		g_hooked = true;
		logger::info("Script::Execute hooked at {:08X} (main thread {})", kExecute, g_mainThread);
		return true;
	}

	bool Hooked() { return g_hooked; }

	void OnFrame(bool a_recording)
	{
		g_mainThread = GetCurrentThreadId();  // xNVSE's main loop message comes on the game's main thread
		g_depth = 0;
		const auto now = std::chrono::steady_clock::now();
		const double dt = g_lastFrame == std::chrono::steady_clock::time_point{} ? 0.0 : std::chrono::duration<double>(now - g_lastFrame).count();
		g_lastFrame = now;
		if (!a_recording) {
			g_frame.clear();
			return;
		}
		double        frameMs = 0.0, topMs = 0.0;
		std::uint32_t top = 0;
		std::scoped_lock l(g_lock);
		for (auto& [id, t] : g_newNames) {
			auto& total = g_data.scripts[id];
			if (total.what.empty()) {
				total.what = std::move(t.what);
				total.plugin = std::move(t.plugin);
				total.type = t.type;
			}
		}
		g_newNames.clear();
		for (const auto& [id, c] : g_frame) {
			const double ms = c.ticks / g_perMs;
			auto&        total = g_data.scripts[id];
			total.runs += c.runs;
			++total.frames;
			total.ms += ms;
			total.worstMs = (std::max)(total.worstMs, c.worst / g_perMs);
			total.worstFrameMs = (std::max)(total.worstFrameMs, ms);
			frameMs += ms;
			if (ms > topMs) {
				topMs = ms;
				top = id;
			}
		}
		g_frame.clear();
		++g_data.frames;
		g_data.secs += (std::min)(dt, 0.25);  // a long frame (loading) counts as a quarter second at most
		g_data.scriptMs += frameMs;
		g_data.worstFrameMs = (std::max)(g_data.worstFrameMs, frameMs);
		if (frameMs >= kSlowFrameMs) {
			++g_data.slowFrames;
			auto& list = g_data.spikes;
			if (list.size() < kKeepSpikes || frameMs > list.back().ms) {
				SYSTEMTIME st{};
				GetLocalTime(&st);
				const auto& s = g_data.scripts[top];
				Spike       spike{ std::format("{:02}:{:02}:{:02}", st.wHour, st.wMinute, st.wSecond), std::format("{:08X} [{}] {}", top, s.plugin, s.what), frameMs, topMs };
				const auto  at = std::ranges::upper_bound(list, frameMs, std::greater<>{}, &Spike::ms);
				list.insert(at, std::move(spike));
				if (list.size() > kKeepSpikes) list.pop_back();
			}
		}
	}

	Snapshot Copy()
	{
		std::scoped_lock l(g_lock);
		return g_data;
	}

	void Restart()
	{
		std::scoped_lock l(g_lock);
		auto names = std::move(g_data.scripts);
		g_data = {};
		// keep what each script is (it is only looked up the first time it runs)
		for (auto& [id, t] : names) {
			auto& n = g_data.scripts[id];
			n.what = std::move(t.what);
			n.plugin = std::move(t.plugin);
			n.type = t.type;
		}
		SYSTEMTIME st{};
		GetLocalTime(&st);
		g_data.started = std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
	}
}

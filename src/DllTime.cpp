#include "DllTime.h"

#include "Data.h"
#include "StackSampler.h"

#include <Windows.h>
#include <Psapi.h>
#include <filesystem>
#include <map>
#include <tuple>

namespace
{
	constexpr double        kHitchMs = 50.0;     // a frame counts as a stutter from here on ...
	constexpr double        kHitchTimes = 3.0;   // ... and when it takes this many times longer than normal
	constexpr double        kFreezeMs = 5000.0;  // longer is a freeze or an alt-tab, not a stutter
	constexpr std::size_t   kKeepHitches = 40;

	struct Module
	{
		std::uintptr_t base = 0, end = 0;
		std::string    name, mod;
		bool           windows = false, game = false;
		int            id = 0;
	};

	struct Count
	{
		std::uint64_t own = 0, calls = 0, waiting = 0, through = 0, stutters = 0;
		double        stutterMs = 0;
	};

	// only used by the sampling thread
	std::vector<Module>                  g_modules;
	std::unordered_map<std::string, int> g_ids;

	std::mutex            g_lock;  // guards what follows
	std::vector<Module>   g_known;  // by id
	std::vector<Count>    g_counts;
	std::vector<DllTime::Hitch> g_hitches;
	DllTime::Data         g_sum;
	double                g_stoppedTotal = 0;
	std::uint64_t         g_stops = 0;

	std::atomic<bool> g_on{ true }, g_running{ false }, g_playing{ false };

	std::string Lower(std::string a_text)
	{
		for (auto& c : a_text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return a_text;
	}

	double Ms()
	{
		static const double per = [] {
			LARGE_INTEGER f;
			QueryPerformanceFrequency(&f);
			return static_cast<double>(f.QuadPart) / 1000.0;
		}();
		LARGE_INTEGER t;
		QueryPerformanceCounter(&t);
		return static_cast<double>(t.QuadPart) / per;
	}

	std::string Clock()
	{
		SYSTEMTIME t{};
		GetLocalTime(&t);
		return std::format("{:02}:{:02}:{:02}", t.wHour, t.wMinute, t.wSecond);
	}

	void ReadModules()
	{
		const HANDLE         me = GetCurrentProcess();
		std::vector<HMODULE> list(2048);
		DWORD                need = 0;
		if (!K32EnumProcessModules(me, list.data(), static_cast<DWORD>(list.size() * sizeof(HMODULE)), &need)) return;
		list.resize((std::min)(list.size(), static_cast<std::size_t>(need / sizeof(HMODULE))));
		wchar_t    winDir[MAX_PATH]{};
		const auto winLen = GetWindowsDirectoryW(winDir, MAX_PATH);
		const auto exe = reinterpret_cast<std::uintptr_t>(GetModuleHandleW(nullptr));

		std::vector<Module> out;
		for (const HMODULE handle : list) {
			MODULEINFO info{};
			wchar_t    path[1024]{};
			if (!K32GetModuleInformation(me, handle, &info, sizeof(info)) || !GetModuleFileNameW(handle, path, 1023)) continue;
			Module m;
			m.base = reinterpret_cast<std::uintptr_t>(info.lpBaseOfDll);
			m.end = m.base + info.SizeOfImage;
			m.name = std::filesystem::path(path).filename().string();
			m.game = m.base == exe;
			m.windows = winLen && _wcsnicmp(path, winDir, winLen) == 0;
			const auto [it, added] = g_ids.try_emplace(Lower(m.name), static_cast<int>(g_ids.size()));
			m.id = it->second;
			if (added) {
				std::scoped_lock l(g_lock);
				g_known.push_back(m);
				g_counts.emplace_back();
			}
			out.push_back(std::move(m));
		}
		std::ranges::sort(out, {}, &Module::base);
		g_modules = std::move(out);
	}

	const Module* Find(std::uint64_t a_address)
	{
		auto it = std::ranges::upper_bound(g_modules, a_address, {}, &Module::base);
		if (it == g_modules.begin()) return nullptr;
		--it;
		return a_address < it->end ? &*it : nullptr;
	}

	// (NV) for the stack reader: an address inside a loaded module (read by the sampling thread only, as g_modules)
	bool InModule(std::uintptr_t a_address) { return Find(a_address) != nullptr; }

	// The DLL the work belongs to: the innermost one that is not part of Windows or the graphics driver (those only work
	// for whoever called them). a_seen gets every DLL in the chain once.
	int Owner(const StackSampler::Shot& a_shot, std::vector<int>& a_seen)
	{
		int owner = -1;
		a_seen.clear();
		for (std::size_t i = 0; i < a_shot.count; ++i) {
			const auto* m = Find(a_shot.frames[i]);
			if (!m || m->windows) continue;
			if (owner < 0) owner = m->id;
			if (std::ranges::find(a_seen, m->id) == a_seen.end()) a_seen.push_back(m->id);
		}
		return owner;
	}

	bool InFront()
	{
		DWORD pid = 0;
		GetWindowThreadProcessId(GetForegroundWindow(), &pid);
		return pid == GetCurrentProcessId();
	}

	struct HitchNow
	{
		std::map<int, std::pair<int, int>> looks;  // id -> looks, of which waiting
		int                                total = 0;
		void Clear() { looks.clear(); total = 0; }
	};

	void EndHitch(HitchNow& a_now, double a_ms, bool a_menu)
	{
		std::scoped_lock l(g_lock);
		if (a_ms >= kFreezeMs) {
			++g_sum.frozen;
			return;
		}
		++g_sum.stutters;
		if (a_now.total == 0) return;
		int top = -1, topLooks = 0, topWaiting = 0;
		for (const auto& [id, n] : a_now.looks) {
			g_counts[static_cast<std::size_t>(id)].stutterMs += a_ms * n.first / a_now.total;
			if (n.first > topLooks) std::tie(top, topLooks, topWaiting) = std::tuple(id, n.first, n.second);
		}
		++g_counts[static_cast<std::size_t>(top)].stutters;
		DllTime::Hitch h;
		h.time = Clock();
		h.dll = g_known[static_cast<std::size_t>(top)].name;
		h.ms = a_ms;
		h.menu = a_menu;
		h.share = 100.0 * topLooks / a_now.total;
		h.waiting = topWaiting * 2 > topLooks;
		const auto at = std::ranges::upper_bound(g_hitches, a_ms, std::greater<>{}, &DllTime::Hitch::ms);
		g_hitches.insert(at, std::move(h));
		if (g_hitches.size() > kKeepHitches) g_hitches.pop_back();
	}

	void Work()
	{
		SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);  // so the game's thread is never left stopped
		HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* high resolution */, TIMER_ALL_ACCESS);
		const auto pause = [&](double a_ms) {
			LARGE_INTEGER due;
			due.QuadPart = -static_cast<LONGLONG>(a_ms * 10000.0);
			if (timer && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer, 1000);
			else Sleep(static_cast<DWORD>(a_ms) + 1);
		};

		const volatile std::uint32_t* frames = Game::FrameCounter();
		StackSampler::Shot shot;
		std::vector<int>   seen;
		HitchNow           hitch;
		std::uint32_t      lastFrame = 0;
		double             lastChange = 0, normal = 16.7, next = 0, modulesAt = -1e9;
		bool               valid = false;  // the running frame was watched from its start
		std::uint32_t      seed = 12345;

		while (true) {
			pause(hitch.total ? 4.0 : 5.0);
			const double now = Ms();
			if (!g_on || !g_playing || !frames || !InFront()) {
				valid = false;
				hitch.Clear();
				lastFrame = 0;
				if (!g_on || !g_playing) pause(200.0);
				continue;
			}
			if (now - modulesAt > 30000.0) {
				modulesAt = now;
				ReadModules();
			}

			const bool          paused = Game::Paused();  // menus: stutters are watched, the normal looks wait
			const std::uint32_t frame = *frames;
			const double        took = now - lastChange;
			const double        limit = (std::max)(kHitchMs, normal * kHitchTimes);
			if (frame != lastFrame) {
				if (valid) {
					const auto passed = frame - lastFrame;
					if (passed < 100) {
						if (took >= limit && passed == 1) EndHitch(hitch, took, paused);
						const double each = took / passed;
						if (each < limit && !paused) normal += (each - normal) * 0.02;
						std::scoped_lock l(g_lock);
						if (!paused) g_sum.secs += took / 1000.0;
						g_sum.frameMs = normal;
					}
				}
				hitch.Clear();
				valid = lastFrame != 0;
				lastFrame = frame;
				lastChange = now;
			}

			const bool hanging = valid && now - lastChange >= limit && now - lastChange < kFreezeMs;
			const bool regular = valid && !paused && now >= next;
			if (!hanging && !regular) continue;
			if (!StackSampler::Take(shot)) {
				next = now + 100.0;
				continue;
			}
			const int owner = Owner(shot, seen);
			if (owner >= 0 && hanging) {
				auto& n = hitch.looks[owner];
				++n.first;
				n.second += shot.waiting;
				++hitch.total;
			}
			std::scoped_lock l(g_lock);
			g_stoppedTotal += shot.stoppedUs;
			g_sum.stoppedMaxUs = (std::max)(g_sum.stoppedMaxUs, shot.stoppedUs);
			g_sum.stoppedUs = g_stoppedTotal / static_cast<double>(++g_stops);
			if (regular) {
				// 70 to 130 ms apart, so the looks do not keep step with the frames
				seed = seed * 1664525u + 1013904223u;
				next = now + 70.0 + (seed >> 16) % 61;
				if (owner >= 0) {
					++g_sum.looks;
					auto& c = g_counts[static_cast<std::size_t>(owner)];
					// (4) work counts as the DLL's own only when its own code is running at that moment. When Windows or the
					// graphics driver is running for it (a hook on the frame's Present: the driver drawing the game's frame),
					// that is counted apart, so an overlay hooking Present is not charged with the game's frame.
					const auto* topModule = shot.count ? Find(shot.frames[0]) : nullptr;
					if (shot.waiting) ++c.waiting;
					else if (topModule && topModule->id == owner) ++c.own;
					else ++c.calls;
					for (const int id : seen) ++g_counts[static_cast<std::size_t>(id)].through;
				}
			}
		}
	}
}

namespace DllTime
{
	bool Start()
	{
		const auto top = reinterpret_cast<std::uintptr_t>(reinterpret_cast<const NT_TIB*>(NtCurrentTeb())->StackBase);
		if (!StackSampler::Attach(GetCurrentThreadId(), top, [](std::uintptr_t a) { return InModule(a); })) return false;
		std::thread(Work).detach();
		g_running = true;
		return true;
	}

	bool Running() { return g_running; }
	bool IsOn() { return g_on; }
	void SetOn(bool a_on) { g_on = a_on; }
	void SetPlaying(bool a_playing) { g_playing = a_playing; }

	void Restart()
	{
		std::scoped_lock l(g_lock);
		for (auto& c : g_counts) c = {};
		g_hitches.clear();
		g_sum = {};
		g_stoppedTotal = 0;
		g_stops = 0;
	}

	Data Get()
	{
		Data                out;
		std::vector<Module> known;
		std::vector<Count>  counts;
		{
			std::scoped_lock l(g_lock);
			out = g_sum;
			out.hitches = g_hitches;
			known = g_known;
			counts = g_counts;
		}
		std::unordered_map<std::string, std::string> mods;
		for (std::size_t i = 0; i < known.size(); ++i) {
			const auto& c = counts[i];
			if (!c.own && !c.calls && !c.waiting && !c.through && !c.stutters && c.stutterMs <= 0) continue;
			Use u;
			u.dll = known[i].name;
			u.game = known[i].game;
			u.mod = u.game ? tr("the game itself") : ModNames::OfDll(reinterpret_cast<void*>(known[i].base), u.dll);
			u.own = c.own;
			u.calls = c.calls;
			u.waiting = c.waiting;
			u.through = c.through;
			u.stutters = c.stutters;
			u.stutterMs = c.stutterMs;
			mods[u.dll] = u.mod;
			out.uses.push_back(std::move(u));
		}
		std::ranges::sort(out.uses, std::greater<>{}, &Use::own);
		for (auto& h : out.hitches) h.mod = mods[h.dll];
		return out;
	}
}

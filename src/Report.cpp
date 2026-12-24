// Turns the counts into words (New Vegas): which scripts take the frame's time, which mod they are from, and the DLLs.

#include "Data.h"

namespace
{
	struct Item
	{
		std::uint32_t      id;
		const ScriptTotal* total;
	};

	std::vector<Item> Sorted(const Snapshot& a_data, double& a_sum)
	{
		std::vector<Item> out;
		a_sum = 0.0;
		for (const auto& [id, t] : a_data.scripts) {
			if (!t.runs) continue;
			a_sum += t.ms;
			out.push_back({ id, &t });
		}
		std::ranges::sort(out, [](const Item& a, const Item& b) { return a.total->ms > b.total->ms; });
		return out;
	}

	std::vector<std::pair<std::string, double>> PerMod(const std::vector<Item>& a_items)
	{
		std::map<std::string, double> mods;
		for (const auto& item : a_items) mods[ModNames::OfPlugin(item.total->plugin)] += item.total->ms;
		std::vector<std::pair<std::string, double>> list(mods.begin(), mods.end());
		std::ranges::sort(list, [](const auto& a, const auto& b) { return a.second > b.second; });
		return list;
	}

	struct Cause
	{
		std::string brief, fix;
	};

	Cause CauseOf(const ScriptTotal& a_t, double a_frames)
	{
		const double perFrame = a_t.ms / (std::max)(1.0, a_frames);
		const double runsPerFrame = static_cast<double>(a_t.runs) / (std::max)(1.0, a_frames);
		const double each = a_t.ms / static_cast<double>((std::max)(std::uint64_t{ 1 }, a_t.runs));
		if (a_t.worstMs >= 50.0 && perFrame < 0.5) {
			return { tr("rare long runs"), tr("It is usually quick, but now and then one run takes very long (a long loop, or work on many items at once): a stutter. Spread that work over several frames.") };
		}
		if (runsPerFrame >= 20.0) {
			return { tr("runs very often"), tf("It runs {:.0f} times every frame (on many objects at once, or a GameMode block on many references). Fewer copies, or leave at once when there is nothing to do.", runsPerFrame) };
		}
		if (each >= 1.0) {
			return { tr("heavy every time"), tr("Each run does a lot of work. Run it less often (a timer or fQuestDelayTime) or do less per run.") };
		}
		return { tr("steady cost"), tr("It runs every frame and adds up. A quest script can run less often with SetQuestDelay.") };
	}

	std::string Minutes(double a_secs) { return a_secs < 90 ? tf("{:.0f} seconds", a_secs) : tf("{:.1f} minutes", a_secs / 60); }

	std::string Wrap(const std::string& a_text, const std::string& a_indent, std::size_t a_width = 100)
	{
		std::string out, line;
		std::size_t i = 0;
		while (i < a_text.size()) {
			const auto e = (std::min)(a_text.find(' ', i), a_text.size());
			const auto word = a_text.substr(i, e - i);
			if (!line.empty() && line.size() + 1 + word.size() + a_indent.size() > a_width) {
				out += (out.empty() ? "" : a_indent) + line + "\n";
				line.clear();
			}
			line += (line.empty() ? "" : " ") + word;
			i = e + 1;
		}
		return out + (out.empty() ? "" : a_indent) + line + "\n";
	}
}

namespace Report
{
	std::vector<Row> Rows(const Snapshot& a_data, std::size_t a_count)
	{
		double           sum = 0.0;
		const auto       items = Sorted(a_data, sum);
		std::vector<Row> out;
		const double     frames = static_cast<double>((std::max)(std::uint64_t{ 1 }, a_data.frames));
		for (std::size_t i = 0; i < items.size() && i < a_count && sum > 0; ++i) {
			const auto& t = *items[i].total;
			Row         row;
			row.script = std::format("{:08X}", items[i].id);
			row.mod = ModNames::OfPlugin(t.plugin);
			row.what = t.what;
			row.share = 100.0 * t.ms / sum;
			row.perMinute = a_data.secs > 0 ? static_cast<double>(t.runs) * 60.0 / a_data.secs : 0.0;
			row.msPerFrame = t.ms / frames;
			row.worstMs = t.worstMs;
			out.push_back(std::move(row));
		}
		return out;
	}

	std::vector<DllRow> DllRows(const DllTime::Data& a_dlls, std::size_t a_count)
	{
		std::vector<DllRow> out;
		if (!a_dlls.looks) return out;
		const double all = static_cast<double>(a_dlls.looks);
		for (const auto& u : a_dlls.uses) {
			if (out.size() >= a_count) break;
			if (!u.own && !u.calls && !u.stutters) continue;
			DllRow row;
			row.dll = u.dll;
			row.mod = u.mod;
			row.game = u.game;
			row.own = 100.0 * static_cast<double>(u.own) / all;
			row.calls = 100.0 * static_cast<double>(u.calls) / all;
			row.ms = a_dlls.frameMs * row.own / 100.0;
			row.waiting = 100.0 * static_cast<double>(u.waiting) / all;
			row.through = 100.0 * static_cast<double>(u.through) / all;
			row.stutters = u.stutters;
			out.push_back(std::move(row));
		}
		return out;
	}

	std::string DllText(const DllTime::Data& a_dlls)
	{
		std::string out = tr("5. DLL TIME ON THE GAME'S MAIN THREAD\n");
		if (!DllTime::Running()) {
			return out + tr("Not recorded: the main thread was not found. See ScriptLagRecorder.log.\n\n");
		}
		if (a_dlls.looks < 600) {
			return out + tf("Not enough yet: {} looks so far, 600 needed (about a minute of play).\n\n", a_dlls.looks);
		}
		const double all = static_cast<double>(a_dlls.looks);
		out += tf("{} looks in {} of play. A normal frame took {:.1f} ms ({:.0f} a second).\n\n", a_dlls.looks, Minutes(a_dlls.secs), a_dlls.frameMs,
			a_dlls.frameMs > 0 ? 1000.0 / a_dlls.frameMs : 0.0);
		out += tr("  work  ms a frame  Windows/driver for it  waiting  through it  stutters  DLL  [mod]\n");
		std::size_t rest = 0;
		for (const auto& row : DllRows(a_dlls, 1000)) {
			if (row.own < 0.1 && row.calls < 0.1 && row.stutters == 0) {
				++rest;
				continue;
			}
			out += std::format("{:5.1f}%  {:10.2f}  {:20.1f}%  {:6.1f}%  {:9.1f}%  {:8}  {}  [{}]\n", row.own, row.ms, row.calls, row.waiting, row.through, row.stutters, row.dll, row.mod);
		}
		if (rest) out += tf("Other DLLs, under 0.1% each: {}\n", rest);
		out += "\n";
		for (const auto& u : a_dlls.uses) {
			const double waiting = 100.0 * static_cast<double>(u.waiting) / all;
			if (!u.game && waiting >= 5.0) {
				out += "   " + Wrap(tf("{} ({}) had the game wait {:.0f}% of the time. For a frame limiter, an upscaler or an ENB that is normal: it is waiting for the next frame or the graphics card.", u.dll, u.mod, waiting), "   ");
			}
		}
		out += tf("\nSTUTTERS (a frame of 50 ms or more, and 3 times longer than normal): {}", a_dlls.stutters);
		if (a_dlls.secs > 0) out += tf(", {:.1f} a minute", static_cast<double>(a_dlls.stutters) * 60.0 / a_dlls.secs);
		out += "\n";
		for (std::size_t i = 0; i < a_dlls.hitches.size() && i < 15; ++i) {
			const auto& h = a_dlls.hitches[i];
			out += tf("{}  {:6.0f} ms  {} {:.0f}%{}  [{}]{}\n", h.time, h.ms, h.dll, h.share, h.waiting ? tr(", waiting (disk, another thread or the graphics card)") : "", h.mod, h.menu ? tr("  (in a menu)") : "");
		}
		if (a_dlls.frozen) out += tf("Left out, 5 seconds or longer: {}\n", a_dlls.frozen);
		return out + "\n";
	}

	std::string Text(const Snapshot& a_data, const DllTime::Data& a_dlls, const std::string& a_now, const std::string& a_gameVersion)
	{
		double       sum = 0.0;
		const auto   items = Sorted(a_data, sum);
		const double frames = static_cast<double>((std::max)(std::uint64_t{ 1 }, a_data.frames));
		const double perFrame = a_data.scriptMs / frames;
		std::string  out;

		out += tf("SCRIPT AND DLL LAG REPORT (FALLOUT NEW VEGAS)\nMade {} by {} {}, game {}. Recording since {}.\n", a_now, kName, kVersion, a_gameVersion, a_data.started);
		out += tf("Recorded: {} of play, {} frames (menus and loading screens left out).\n\n", Minutes(a_data.secs), a_data.frames);

		out += tr("1. THE SHORT ANSWER\n");
		if (!Scripts::Hooked()) {
			out += tr("Scripts: not recorded (see ScriptLagRecorder.log).\n");
		} else if (a_data.secs < 60) {
			out += tr("Scripts: not enough play yet. Play 10 minutes or more, with a fight and a town, then make the report again.\n");
		} else {
			const char* verdict = perFrame < 1.0 ? tr("Scripts are light.") : perFrame < 3.0 ? tr("Scripts take a noticeable part of every frame.") : tr("Scripts take a large part of every frame: they lower the frame rate.");
			out += tf("{}\nScripts took {:.2f} ms of every frame on average ({:.1f}% of a 60 fps frame). Frames in which scripts took 5 ms or more: {} ({:.2f}%). Most in one frame: {:.1f} ms.\n",
				verdict, perFrame, 100.0 * perFrame / 16.7, a_data.slowFrames, 100.0 * static_cast<double>(a_data.slowFrames) / frames, a_data.worstFrameMs);
			std::string top;
			const auto  perMod = PerMod(items);
			for (std::size_t i = 0; i < perMod.size() && i < 3 && sum > 0; ++i) {
				const double share = 100.0 * perMod[i].second / sum;
				if (share >= 5.0) top += std::format("{}{} ({:.0f}%)", top.empty() ? "" : ", ", perMod[i].first, share);
			}
			if (!top.empty()) out += tf("Biggest: {}.\n", top);
			out += tr("(1 ms and 3 ms a frame are this mod's own rough marks, not official limits.)\n");
		}
		if (a_dlls.looks >= 600) {
			std::string top;
			int         n = 0;
			for (const auto& row : DllRows(a_dlls, 1000)) {
				if (row.game || row.own < 1.0 || n == 3) continue;
				++n;
				top += tf("{}{} ({:.1f}%, {:.1f} ms of every frame)", top.empty() ? "" : ", ", row.dll, row.own, row.ms);
			}
			out += top.empty() ? std::string(tr("DLLs: no mod's DLL used 1% or more of the main thread's time.\n")) : tf("DLLs using the most time: {}.\n", top);
		}
		out += "\n";

		if (sum > 0) {
			out += tr("2. SCRIPT TIME PER MOD\n");
			const auto list = PerMod(items);
			double     rest = 0.0;
			for (std::size_t i = 0; i < list.size(); ++i) {
				const double share = 100.0 * list[i].second / sum;
				if (i < 15 && share >= 0.5) out += std::format("{:5.1f}%  {:7.3f} ms/frame  {}\n", share, list[i].second / frames, list[i].first);
				else rest += share;
			}
			out += tf("{:5.1f}%  all other mods together\n\n", rest);

			out += tr("3. HEAVIEST SCRIPTS\n");
			int number = 0;
			for (const auto& item : items) {
				const auto&  t = *item.total;
				const double share = 100.0 * t.ms / sum;
				if (number >= 15 || (share < 1.0 && t.worstMs < 20.0)) {
					if (number >= 15 || share < 0.2) break;
					continue;
				}
				++number;
				const auto cause = CauseOf(t, frames);
				out += std::format("\n{}. {:08X}  {}\n", number, item.id, t.what);
				out += tf("   Mod:    {}\n", ModNames::OfPlugin(t.plugin));
				out += tf("   Share:  {:.1f}% of all script time, {:.3f} ms of every frame\n", share, t.ms / frames);
				out += tf("   Runs:   {} ({:.1f} a frame), longest run {:.2f} ms, most in one frame {:.2f} ms\n", t.runs, static_cast<double>(t.runs) / frames, t.worstMs, t.worstFrameMs);
				out += tr("   Why:    ") + Wrap(cause.brief + ". " + cause.fix, "           ");
			}
			out += "\n";
		}

		out += tr("4. HEAVIEST FRAMES FOR SCRIPTS\n");
		if (a_data.spikes.empty()) out += tr("None with 5 ms or more.\n");
		for (std::size_t i = 0; i < a_data.spikes.size() && i < 15; ++i) {
			const auto& s = a_data.spikes[i];
			out += tf("{}  {:6.1f} ms all scripts, biggest {:6.1f} ms: {}\n", s.time, s.ms, s.scriptMs, s.script);
		}

		out += "\n" + DllText(a_dlls);

		out += tr("\nHOW TO READ THIS\n"
		          "SCRIPTS: New Vegas runs its scripts inside the frame, one after another, so script time is frame time: slow scripts lower the frame rate.\n"
		          "Each script's own time is counted; time in a script it starts counts for that script. The script number is its form ID: the first two digits are its plugin's place in the load order.\n"
		          "The fixes are general advice from the numbers; the scripts themselves were not read. Send a mod's part of this report to its author.\n"
		          "DLLS: time spent here makes every frame longer. The numbers are estimates from about 10 looks a second; small ones can be off.\n"
		          "Work: the DLL's own code was running. Windows/driver for it: Windows or the graphics driver was busy for it. Through it: it was somewhere in the call chain.\n"
		          "Only the main thread is looked at. Work on other threads and on the graphics card is not in here.\n");
		return out;
	}
}

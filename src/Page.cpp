// What the window shows (drawn by Overlay.cpp every frame while it is open), New Vegas.

#include "Data.h"

#include <Windows.h>
#include <shellapi.h>

#include "imgui.h"

namespace
{
	namespace im = ImGui;
	using ImVec4 = ::ImVec4;

	const ImVec4 kGreen{ 0.55f, 0.9f, 0.55f, 1.0f };
	const ImVec4 kRed{ 1.0f, 0.55f, 0.45f, 1.0f };
	const ImVec4 kYellow{ 1.0f, 0.85f, 0.35f, 1.0f };

	// a translated label with a fixed ImGui id, so switching the language keeps what is open
	std::string Id(const char* a_en, const char* a_id) { return std::string(tr(a_en)) + "###" + a_id; }

	void LanguageBox()
	{
		static std::vector<Lang::Language> list;
		static int                         shownFor = -1;
		if (shownFor < 0 || im::IsWindowAppearing()) {
			list = Lang::Available();
			shownFor = 1;
		}
		std::string current = Lang::Current();
		const char* name = current.c_str();
		for (const auto& l : list) if (l.code == current) name = l.name.c_str();
		im::SetNextItemWidth(220.0f);
		if (im::BeginCombo(Id("Language", "lang").c_str(), name)) {
			for (const auto& l : list) {
				if (im::Selectable(l.name.c_str(), l.code == current)) Recorder::SetLanguage(l.code);
			}
			im::EndCombo();
		}
		if (current != "en") {
			im::SameLine();
			im::TextDisabled("%s", Lang::LoadNote().c_str());
		}
	}

	// the key's name as Windows gives it ("F8", "Num 5")
	std::string KeyName(int a_vk)
	{
		if (a_vk <= 0) return tr("none");
		UINT scan = MapVirtualKeyW(static_cast<UINT>(a_vk), MAPVK_VK_TO_VSC);
		switch (a_vk) {
		case VK_PRIOR: case VK_NEXT: case VK_END: case VK_HOME: case VK_LEFT: case VK_UP: case VK_RIGHT: case VK_DOWN:
		case VK_INSERT: case VK_DELETE: case VK_DIVIDE: case VK_NUMLOCK: case VK_RCONTROL: case VK_RMENU:
			scan |= 0x100;  // extended keys
			break;
		default:
			break;
		}
		wchar_t name[64]{};
		if (scan && GetKeyNameTextW(static_cast<LONG>(scan << 16), name, 63) > 0) {
			char out[256]{};
			WideCharToMultiByte(CP_UTF8, 0, name, -1, out, 255, nullptr, nullptr);
			return out;
		}
		return std::format("#{}", a_vk);
	}

	// "What does this mean?": the tables in plain words, for players who are not modders. Each line says what was found
	// and what to do about it. Thresholds: a frame at 60 FPS has 16.7 ms; a DLL or the scripts using 2 ms or more of
	// every frame is a big part of it, 0.7 ms a noticeable one. In New Vegas scripts run inside the frame, so their time
	// lowers the FPS, and one long run is a stutter.
	bool g_explain = false;

	void Say(const ImVec4& a_color, const std::string& a_text)
	{
		im::Bullet();
		im::PushStyleColor(ImGuiCol_Text, a_color);
		im::TextWrapped("%s", a_text.c_str());
		im::PopStyleColor();
	}

	void Hint(const std::string& a_text)
	{
		im::Indent();
		im::TextWrapped("%s", a_text.c_str());
		im::Unindent();
	}

	std::string ModOf(const std::string& a_mod, const std::string& a_file)
	{
		return a_mod.empty() || a_mod == tr("not found") ? a_file : a_mod;
	}

	void Explain(double a_minutes, double a_perFrame, const std::vector<Row>& a_rows, const std::vector<DllRow>& a_dlls, const DllTime::Data& a_sums)
	{
		if (!im::CollapsingHeader(Id("What it means", "explain").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) return;
		im::PushTextWrapPos(0.0f);
		const double dllMinutes = a_sums.secs / 60.0;
		if (a_minutes < 3.0 && dllMinutes < 3.0) {
			Say(kYellow, tr("Not enough recorded yet. Play for at least 5 minutes where the game feels slow or stutters, then look here again."));
			im::PopTextWrapPos();
			return;
		}
		bool found = false;

		// 1. how the game runs
		if (a_sums.frameMs > 0.0 && dllMinutes > 0.0) {
			const double fps = 1000.0 / a_sums.frameMs;
			const double perMin = static_cast<double>(a_sums.stutters) / dllMinutes;
			const auto&  color = fps < 30.0 || perMin > 5.0 ? kRed : fps < 50.0 || perMin > 1.0 ? kYellow : kGreen;
			Say(color, tf("Your game runs at about {:.0f} FPS, with {:.1f} stutters a minute (a stutter: one frame that takes longer than 50 ms).", fps, perMin));
			if (perMin <= 1.0) Hint(tr("Hardly any stutters: that is good."));
			else if (perMin <= 5.0) Hint(tr("Some stutters. The DLL lines below say which mod the game was busy in when they happened."));
			else Hint(tr("Many stutters. The DLL lines below say which mod the game was busy in when they happened."));
		}

		// 2. DLL mods: what each costs of every frame
		int heavy = 0;
		for (const auto& d : a_dlls) {
			if (d.game || d.ms < 0.7 || heavy >= 3) continue;
			++heavy;
			found = true;
			const double ofFrame = 100.0 * d.ms / 16.7;
			Say(d.ms >= 2.0 ? kRed : kYellow, tf("{} ({}) uses {:.1f} ms of every frame: about {:.0f}% of a frame at 60 FPS.", ModOf(d.mod, d.dll), d.dll, d.ms, ofFrame));
			Hint(d.ms >= 2.0 ? tr("That is a lot for one mod. If your FPS is low, look for an update or a lighter setting of this mod, or try the game once without it to see the difference.") :
				tr("Noticeable, but not much on its own. Only worth looking at if your FPS is low."));
		}
		std::uint64_t allStutters = 0;
		const DllRow* worst = nullptr;
		for (const auto& d : a_dlls) {
			allStutters += d.stutters;
			if (!d.game && (!worst || d.stutters > worst->stutters)) worst = &d;
		}
		if (worst && worst->stutters >= 3 && allStutters > 0 && worst->stutters * 10 >= allStutters * 3) {
			found = true;
			Say(kYellow, tf("In {} of {} stutters the game was busiest in {} ({}).", worst->stutters, allStutters, ModOf(worst->mod, worst->dll), worst->dll));
			Hint(tr("This mod is the most likely cause of your stutters. Look for an update of it, or try the game once without it."));
		}
		if (!heavy) {
			Say(kGreen, tr("DLL mods: none of them takes a big part of the game's time."));
			const DllRow* game = nullptr;
			for (const auto& d : a_dlls)
				if (d.game) game = &d;
			if (game) Hint(tf("Most of the work is the game itself ({:.1f} ms of every frame). That is normal.", game->ms));
		}

		// 3. scripts (they run inside the frame in New Vegas)
		if (a_minutes >= 3.0) {
			if (a_perFrame < 0.7) {
				Say(kGreen, tf("Scripts: fine. All scripts together take {:.2f} ms of every frame.", a_perFrame));
			} else {
				found = true;
				Say(a_perFrame >= 2.0 ? kRed : kYellow, tf("All scripts together take {:.1f} ms of every frame: about {:.0f}% of a frame at 60 FPS.", a_perFrame, 100.0 * a_perFrame / 16.7));
				Hint(tr("Scripts run inside the frame in New Vegas, so this lowers your FPS."));
			}
			int named = 0;
			for (const auto& r : a_rows) {
				if (named >= 3 || (r.msPerFrame < 0.3 && r.worstMs < 50.0)) continue;
				++named;
				found = true;
				const auto mod = r.mod.empty() ? std::string(tr("an unknown mod")) : r.mod;
				if (r.msPerFrame >= 0.3)
					Say(r.msPerFrame >= 1.0 ? kRed : kYellow, tf("Script {} from {} takes {:.2f} ms of every frame ({}).", r.script, mod, r.msPerFrame, r.what));
				if (r.worstMs >= 50.0)
					Say(kYellow, tf("One run of script {} from {} took {:.0f} ms: that is a stutter by itself.", r.script, mod, r.worstMs));
				Hint(tr("Look for an update or a setting of that mod that does less. Do not remove a script mod from a save you keep playing: try it on a copy of the save."));
			}
		}

		if (!found) Say(kGreen, tr("Nothing stands out: no mod is slowing your game."));
		im::Spacing();
		im::TextDisabled("%s", tr("To ask for help, press \"Make a report\", then \"Copy the report\", and paste it on the mod page."));
		im::PopTextWrapPos();
	}

	void HotkeyRow()
	{
		const auto line = tf("Hotkey: {}", KeyName(Recorder::Hotkey()));
		im::TextUnformatted(line.c_str());
		im::SameLine();
		if (Overlay::Listening()) {
			im::TextColored(kYellow, "%s", tr("Press the key now (Esc: cancel)"));
		} else {
			if (im::Button(Id("Set hotkey", "sethot").c_str())) Overlay::ListenForKey();
			im::SetItemTooltip("%s", tr("The key that opens and closes this window. The holotape always works too."));
			if (Recorder::Hotkey() != 0) {
				im::SameLine();
				if (im::Button(Id("Clear", "clearhot").c_str())) Recorder::SetHotkey(0);
			}
		}
	}
}

namespace Page
{
	void Render(bool& a_open)
	{
		Recorder::PageShown();
		LanguageBox();
		im::SameLine();
		im::SetCursorPosX((std::max)(im::GetCursorPosX(), im::GetWindowContentRegionMax().x - im::CalcTextSize(tr("Close")).x - im::GetStyle().FramePadding.x * 2));
		if (im::Button(Id("Close", "close").c_str())) a_open = false;
		HotkeyRow();
		im::Separator();
		const auto status = Recorder::GetStatus();
		if (status == Recorder::Status::kFailed) {
			im::TextColored(kRed, "%s", tr("Scripts cannot be recorded (another mod changed the game's script runner first). See ScriptLagRecorder.log. DLL time still is."));
		} else {
			bool on = status == Recorder::Status::kRecording;
			if (im::Checkbox(Id("Record script time", "rec").c_str(), &on)) Recorder::SetOn(on);
			im::SameLine();
		}
		if (DllTime::Running()) {
			bool dlls = DllTime::IsOn();
			if (im::Checkbox(Id("Record DLL time", "dll").c_str(), &dlls)) Recorder::SetDllsOn(dlls);
			im::SetItemTooltip("%s", tr("Looks about 10 times a second at which DLL the game is busy in."));
		} else {
			im::TextColored(kYellow, "%s", tr("DLL time could not be started"));
		}

		double     minutes = 0.0, perFrame = 0.0;
		const auto rows = Recorder::LiveRows(minutes, perFrame);
		const auto line = tf("{:.1f} minutes of play recorded. Scripts take {:.2f} ms of every frame.", minutes, perFrame);
		im::TextUnformatted(line.c_str());
		DllTime::Data sums;
		const auto    dlls = Recorder::LiveDlls(sums);
		const auto    frame = tf("{} looks at the DLLs. A normal frame takes {:.1f} ms. {} stutters.", sums.looks, sums.frameMs, sums.stutters);
		im::TextUnformatted(frame.c_str());

		const bool working = Recorder::Working();
		im::BeginDisabled(working);
		if (im::Button((working ? Id("Working...", "report") : Id("Make a report", "report")).c_str())) Recorder::AskReport();
		im::EndDisabled();
		im::SameLine();
		if (im::Button(Id("Start over", "restart").c_str())) Recorder::AskRestart();
		im::SetItemTooltip("%s", tr("Forgets what was counted so far, for a clean test."));
		im::SameLine();
		if (im::Button(Id("Open the report folder", "folder").c_str())) {
			ShellExecuteW(nullptr, L"open", Recorder::Folder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
		}

		std::string path;
		const auto  report = Recorder::LastReport(path);
		if (!report.empty()) {
			im::SameLine();
			if (im::Button(Id("Copy the report", "copy").c_str())) im::SetClipboardText(report.c_str());
		}
		im::SameLine();
		im::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.45f, 0.25f, 1.0f));
		if (im::Button((g_explain ? Id("Hide the explanation", "explainbtn") : Id("What does this mean?", "explainbtn")).c_str())) g_explain = !g_explain;
		im::PopStyleColor();
		im::SetItemTooltip("%s", tr("Says in plain words what the numbers mean and what to do about them."));
		im::Separator();

		if (g_explain) {
			Explain(minutes, perFrame, rows, dlls, sums);
			im::Separator();
		}

		if (im::CollapsingHeader(Id("Heaviest scripts now", "heavy").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
			if (rows.empty()) {
				im::TextUnformatted(tr("Nothing yet. Play for a few minutes."));
			} else if (im::BeginTable("heavy", 7, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable)) {
				im::TableSetupColumn(tr("Script"), ImGuiTableColumnFlags_WidthStretch, 0.9f);
				im::TableSetupColumn(tr("What"), ImGuiTableColumnFlags_WidthStretch, 2.6f);
				im::TableSetupColumn(tr("Mod"), ImGuiTableColumnFlags_WidthStretch, 2.2f);
				im::TableSetupColumn(tr("Share"), ImGuiTableColumnFlags_WidthStretch, 0.7f);
				im::TableSetupColumn(tr("Of every frame"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
				im::TableSetupColumn(tr("Runs a minute"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
				im::TableSetupColumn(tr("Longest"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
				im::TableHeadersRow();
				for (const auto& row : rows) {
					const auto cell = [](const std::string& a_text) {
						im::TableNextColumn();
						im::PushTextWrapPos(0.0f);
						im::TextUnformatted(a_text.c_str());
						im::PopTextWrapPos();
					};
					im::TableNextRow();
					cell(row.script);
					cell(row.what);
					cell(row.mod);
					cell(std::format("{:.0f}%", row.share));
					cell(tf("{:.3f} ms", row.msPerFrame));
					cell(std::format("{:.0f}", row.perMinute));
					cell(tf("{:.1f} ms", row.worstMs));
				}
				im::EndTable();
			}
		}

		if (im::CollapsingHeader(Id("DLLs using the most time", "dlls").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
			if (dlls.empty()) {
				im::TextUnformatted(tr("Nothing yet. Play for a few minutes."));
			} else if (im::BeginTable("dlls", 6, ImGuiTableFlags_RowBg | ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable)) {
				im::TableSetupColumn(tr("DLL"), ImGuiTableColumnFlags_WidthStretch, 2.2f);
				im::TableSetupColumn(tr("Mod"), ImGuiTableColumnFlags_WidthStretch, 2.8f);
				im::TableSetupColumn(tr("Work"), ImGuiTableColumnFlags_WidthStretch, 0.8f);
				im::TableSetupColumn(tr("Of every frame"), ImGuiTableColumnFlags_WidthStretch, 1.0f);
				im::TableSetupColumn(tr("Windows/driver for it"), ImGuiTableColumnFlags_WidthStretch, 1.1f);
				im::TableSetupColumn(tr("Busiest in stutters"), ImGuiTableColumnFlags_WidthStretch, 1.1f);
				im::TableHeadersRow();
				for (const auto& row : dlls) {
					const auto cell = [](const std::string& a_text) {
						im::TableNextColumn();
						im::PushTextWrapPos(0.0f);
						im::TextUnformatted(a_text.c_str());
						im::PopTextWrapPos();
					};
					im::TableNextRow();
					cell(row.dll);
					cell(row.mod);
					cell(std::format("{:.1f}%", row.own));
					cell(tf("{:.2f} ms", row.ms));
					cell(std::format("{:.1f}%", row.calls));
					cell(std::format("{}", row.stutters));
				}
				im::EndTable();
			}
		}

		if (!report.empty() && im::CollapsingHeader(Id("The report", "reporttext").c_str(), ImGuiTreeNodeFlags_DefaultOpen)) {
			im::PushTextWrapPos(0.0f);
			im::TextColored(kGreen, "%s", tf("Saved: {}", path).c_str());
			im::TextUnformatted(report.c_str());
			im::PopTextWrapPos();
		}
	}
}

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
		im::Separator();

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

// Which mod a DLL or a plugin belongs to (New Vegas).
// Mod Organizer 2 shows the game one merged Data folder. Windows still knows where a file really is once it is mapped
// into memory, so the real folder (the mod's own folder) is asked for that way. Vortex and manual installs put the file
// in Data itself: then only "Data folder" or the archive's name can be given.

#include "Data.h"

#include <Windows.h>
#include <Psapi.h>

namespace
{
	std::mutex                                                g_lock;
	std::unordered_map<std::string, std::string>              g_names;
	std::unordered_map<std::string, std::vector<std::string>> g_archives;  // script -> archives that hold it
	std::unordered_map<std::string, std::string>              g_archiveMod;
	bool                                                      g_indexed = false;

	std::string Lower(std::string a_text)
	{
		for (auto& c : a_text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
		return a_text;
	}

	std::string Utf8(const std::wstring& a_text)
	{
		if (a_text.empty()) return {};
		const int   n = WideCharToMultiByte(CP_UTF8, 0, a_text.data(), static_cast<int>(a_text.size()), nullptr, 0, nullptr, nullptr);
		std::string out(static_cast<std::size_t>(n), '\0');
		WideCharToMultiByte(CP_UTF8, 0, a_text.data(), static_cast<int>(a_text.size()), out.data(), n, nullptr, nullptr);
		return out;
	}

	std::wstring RealPath(const std::filesystem::path& a_path)
	{
		std::wstring out;
		const HANDLE file = CreateFileW(a_path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
		if (file == INVALID_HANDLE_VALUE) return out;
		if (const HANDLE map = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr)) {
			if (void* view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 1)) {
				wchar_t     buf[2048]{};
				const DWORD n = K32GetMappedFileNameW(GetCurrentProcess(), view, buf, 2047);
				out.assign(buf, n);
				UnmapViewOfFile(view);
			}
			CloseHandle(map);
		}
		CloseHandle(file);
		return out;
	}

	// ...\<mod folder>\<a_levels more>: the mod folder's name; empty when that is the game's Data folder
	std::string FolderAbove(const std::wstring& a_real, int a_levels)
	{
		std::filesystem::path p(a_real);
		for (int i = 0; i < a_levels; ++i) p = p.parent_path();
		const std::string name = Utf8(p.filename().wstring());
		return Lower(name) == "data" ? std::string{} : name;
	}

}

namespace ModNames
{
	std::string OfDll(void* a_module, const std::string& a_name)
	{
		const std::string key = "*" + Lower(a_name);
		std::scoped_lock  l(g_lock);
		if (const auto it = g_names.find(key); it != g_names.end()) return it->second;
		std::string name = tr("not found");
		try {
			wchar_t     buf[2048]{};
			const DWORD n = K32GetMappedFileNameW(GetCurrentProcess(), a_module, buf, 2047);
			// ...\<mod folder>\NVSE\Plugins\x.dll
			const std::filesystem::path path(std::wstring(buf, n));
			const auto                  parent = Lower(Utf8(path.parent_path().filename().wstring()));
			const auto                  above = Lower(Utf8(path.parent_path().parent_path().filename().wstring()));
			if (parent == "plugins" && above == "nvse") {
				const auto mod = FolderAbove(path.wstring(), 3);
				name = mod.empty() ? tr("Data folder") : mod;
			} else {
				std::string up;
				for (auto p = path; p.has_parent_path() && p != p.parent_path(); p = p.parent_path()) {
					if (Lower(Utf8(p.filename().wstring())) == "nvse") {
						up = FolderAbove(p.wstring(), 1);
						if (up.empty()) up = tr("Data folder");
						break;
					}
				}
				name = !up.empty() ? up : n ? tf("in the folder {}", Utf8(path.parent_path().filename().wstring())) : std::string(tr("not found"));
			}
		} catch (const std::exception& e) {
			logger::warn("mod of {} not found: {}", a_name, e.what());
		}
		return g_names[key] = name;
	}
}

namespace ModNames
{
	// the Mod Organizer folder the plugin is in; the plugin's own name when it sits in Data itself
	std::string OfPlugin(const std::string& a_plugin)
	{
		const std::string key = "@" + Lower(a_plugin);
		std::scoped_lock  l(g_lock);
		if (const auto it = g_names.find(key); it != g_names.end()) return it->second;
		std::string name = a_plugin;
		try {
			const auto real = RealPath(Game::DataFolder() / std::filesystem::u8path(a_plugin));
			const auto mod = real.empty() ? std::string{} : FolderAbove(real, 1);
			if (!mod.empty()) name = mod + " (" + a_plugin + ")";
		} catch (const std::exception& e) {
			logger::warn("mod of {} not found: {}", a_plugin, e.what());
		}
		return g_names[key] = name;
	}
}

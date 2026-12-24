// The log: Documents\My Games\FalloutNV\NVSE\ScriptLagRecorder.log, one line per call, flushed at once.

#include "Common.h"

namespace
{
	std::mutex    g_lock;
	std::ofstream g_file;
}

namespace Log
{
	void Open()
	{
		std::scoped_lock l(g_lock);
		const auto       dir = Game::MyGames() / "NVSE";
		std::error_code  ec;
		std::filesystem::create_directories(dir, ec);
		g_file.open(dir / "ScriptLagRecorder.log", std::ios::out | std::ios::trunc);
	}

	void Write(int a_level, const std::string& a_text)
	{
		SYSTEMTIME t{};
		GetLocalTime(&t);
		static const char* kLevel[] = { "I", "W", "E" };
		std::scoped_lock l(g_lock);
		if (!g_file.is_open()) return;
		g_file << std::format("[{:02}:{:02}:{:02}.{:03}] [{}] {}\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, kLevel[a_level < 0 || a_level > 2 ? 0 : a_level], a_text);
		g_file.flush();
	}
}

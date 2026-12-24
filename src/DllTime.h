#pragma once
// Which DLL the game's main thread is busy in. About 10 looks a second while you play, more while a frame hangs.

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace DllTime
{
	struct Use
	{
		std::string   dll, mod;
		bool          game = false;   // Fallout4.exe itself
		std::uint64_t own = 0;        // looks in which its own code was running
		std::uint64_t calls = 0;      // (4) looks in which Windows or the graphics driver was busy on its behalf
		std::uint64_t waiting = 0;    // looks in which it had the thread wait (sleep, lock, disk, graphics card)
		std::uint64_t through = 0;    // looks in which it was anywhere in the call chain
		std::uint64_t stutters = 0;   // stutters in which it was the busiest
		double        stutterMs = 0;  // time in stutters, shared out by the looks taken
	};

	struct Hitch
	{
		std::string time, dll, mod;
		double      ms = 0;
		double      share = 0;        // of the looks in this stutter
		bool        waiting = false;
		bool        menu = false;     // a menu that pauses the game was open
	};

	struct Data
	{
		std::vector<Use>   uses;      // most own work first
		std::vector<Hitch> hitches;   // longest first
		std::uint64_t      looks = 0;
		double             secs = 0, frameMs = 0, stoppedUs = 0, stoppedMaxUs = 0;
		std::uint64_t      stutters = 0, frozen = 0;
	};

	bool Start();      // call it on the game's main thread
	bool Running();
	bool IsOn();
	void SetOn(bool a_on);
	void SetPlaying(bool a_playing);  // false: main menu, loading screen
	void Restart();
	Data Get();        // finds mod names: never on a game thread
}

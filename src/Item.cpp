// The Lag Recorder item (ALCH 0x800 in ScriptLagRecorder.esp). Using an Aid item from the Pip-Boy goes through
// Actor::EquipItem (0x88C650 in 1.4.0.525; xNVSE's s_Actor_EquipItem), which for an Aid item uses it up. For the
// player and our item the window opens instead, and the game's own code is not run: the item is not used up, and its
// effect never applies.
// (xNVSE's OnActorEquip event is not used: the game only reports equip events for items that carry a script.)
//
// The hook: the function's first 6 bytes (push ebp / mov ebp,esp / sub esp,8) are copied into a small piece of code
// that jumps back into the function; the start of the function jumps to EquipHook. When the start does not hold those
// bytes (another mod hooked it first), the item does nothing and the log says so; the hotkey still works.

#include "Data.h"

namespace
{
	constexpr std::uintptr_t kEquipItem = 0x0088C650;
	constexpr std::uintptr_t kThePlayer = 0x011DEA3C;  // PlayerCharacter* (compared in EquipItem itself)
	constexpr std::uint8_t   kStart[6] = { 0x55, 0x8B, 0xEC, 0x83, 0xEC, 0x08 };

	using EquipFn = void(__thiscall*)(void*, void*, std::uint32_t, void*, std::uint32_t, bool, std::uint32_t);
	EquipFn                    g_equip = nullptr;
	std::atomic<std::uint32_t> g_id{ 0 };

	std::uint32_t IdOf(const void* a_form)
	{
		__try {
			return *reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(a_form) + 0x0C);
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return 0;
		}
	}

	__declspec(noinline) void Used()
	{
		logger::info("Lag Recorder item used: opening the window");
		Overlay::Open();
	}

	void __fastcall EquipHook(void* a_actor, void*, void* a_item, std::uint32_t a_count, void* a_extra, std::uint32_t a_unk3, bool a_lock, std::uint32_t a_unk5)
	{
		const auto id = g_id.load();
		if (id && a_item && a_actor == *reinterpret_cast<void* const*>(kThePlayer) && IdOf(a_item) == id) {
			Used();
			return;
		}
		g_equip(a_actor, a_item, a_count, a_extra, a_unk3, a_lock, a_unk5);
	}
}

namespace Item
{
	void SetFormID(std::uint32_t a_id) { g_id = a_id; }

	bool Install()
	{
		auto* code = reinterpret_cast<std::uint8_t*>(kEquipItem);
		if (std::memcmp(code, kStart, sizeof(kStart)) != 0) {
			logger::error("Actor::EquipItem does not start as in 1.4.0.525 (another mod hooked it first?): the Lag Recorder item does nothing, the hotkey still works");
			return false;
		}
		auto* back = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
		if (!back) return false;
		std::memcpy(back, kStart, sizeof(kStart));
		back[6] = 0xE9;
		const auto rest = static_cast<std::int32_t>(kEquipItem + sizeof(kStart) - (reinterpret_cast<std::uintptr_t>(back) + 11));
		std::memcpy(back + 7, &rest, 4);
		g_equip = reinterpret_cast<EquipFn>(back);
		DWORD old = 0;
		if (!VirtualProtect(code, 5, PAGE_EXECUTE_READWRITE, &old)) return false;
		const auto jump = static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(&EquipHook) - (kEquipItem + 5));
		code[0] = 0xE9;
		std::memcpy(code + 1, &jump, 4);
		VirtualProtect(code, 5, old, &old);
		FlushInstructionCache(GetCurrentProcess(), code, 5);
		logger::info("Actor::EquipItem hooked at {:08X} (the Lag Recorder item)", kEquipItem);
		return true;
	}
}

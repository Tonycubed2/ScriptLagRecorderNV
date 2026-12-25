// A 5-byte jump at the start of a game function, to our hook; the trampoline returned runs the original.
//
// When the function still starts as in FalloutNV.exe 1.4.0.525 (a_start), its first bytes are copied into the
// trampoline. When another mod has already put its own jump there (E9 rel32), our jump takes its place and the
// trampoline jumps on to that mod's hook, so both run: ours first, then theirs, then the game's function.
// Anything else at the start is left alone (the hook is not made).

#include "Data.h"

namespace Detour
{
	void* Install(std::uintptr_t a_at, const std::uint8_t* a_start, std::size_t a_len, void* a_hook, const char* a_what)
	{
		auto* code = reinterpret_cast<std::uint8_t*>(a_at);
		auto* back = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 64, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
		if (!back) return nullptr;
		if (std::memcmp(code, a_start, a_len) == 0) {
			std::memcpy(back, a_start, a_len);
			back[a_len] = 0xE9;
			const auto rest = static_cast<std::int32_t>(a_at + a_len - (reinterpret_cast<std::uintptr_t>(back) + a_len + 5));
			std::memcpy(back + a_len + 1, &rest, 4);
		} else if (code[0] == 0xE9) {
			std::int32_t rel = 0;
			std::memcpy(&rel, code + 1, 4);
			const std::uintptr_t theirs = a_at + 5 + rel;
			back[0] = 0xE9;
			const auto to = static_cast<std::int32_t>(theirs - (reinterpret_cast<std::uintptr_t>(back) + 5));
			std::memcpy(back + 1, &to, 4);
			HMODULE module = nullptr;
			wchar_t name[MAX_PATH]{};
			if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(theirs), &module))
				GetModuleFileNameW(module, name, MAX_PATH - 1);
			logger::info("{}: another mod hooked it first ({}): ours runs first, then theirs", a_what,
				name[0] ? std::filesystem::path(name).filename().string() : std::format("{:08X}", theirs));
		} else {
			logger::error("{} does not start as in 1.4.0.525 and is no plain jump either (bytes {:02X} {:02X} {:02X} {:02X} {:02X}): not hooked",
				a_what, code[0], code[1], code[2], code[3], code[4]);
			VirtualFree(back, 0, MEM_RELEASE);
			return nullptr;
		}
		DWORD old = 0;
		if (!VirtualProtect(code, 5, PAGE_EXECUTE_READWRITE, &old)) return nullptr;
		const auto jump = static_cast<std::int32_t>(reinterpret_cast<std::uintptr_t>(a_hook) - (a_at + 5));
		code[0] = 0xE9;
		std::memcpy(code + 1, &jump, 4);
		VirtualProtect(code, 5, old, &old);
		FlushInstructionCache(GetCurrentProcess(), code, 5);
		return back;
	}
}

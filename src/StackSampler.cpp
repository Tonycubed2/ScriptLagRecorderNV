#include "StackSampler.h"

#include <algorithm>
#include <cstring>

namespace
{
	constexpr std::size_t kCopyBytes = 64 * 1024;  // the newest 64 KB of the stack: deep enough for the call chain

	HANDLE                   g_thread = nullptr;
	std::uintptr_t           g_top = 0;
	StackSampler::IsCodeFn   g_isCode = nullptr;
	std::uintptr_t           g_ntLo = 0, g_ntHi = 0, g_w32Lo = 0, g_w32Hi = 0;
	alignas(16) std::uint8_t g_copy[kCopyBytes];

	bool SafeCopy(void* a_dst, const void* a_src, std::size_t a_len)
	{
		__try {
			std::memcpy(a_dst, a_src, a_len);
			return true;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return false;
		}
	}

	void Range(const wchar_t* a_name, std::uintptr_t& a_lo, std::uintptr_t& a_hi)
	{
		if (auto* mod = GetModuleHandleW(a_name)) {
			const auto* base = reinterpret_cast<const std::uint8_t*>(mod);
			const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
			a_lo = reinterpret_cast<std::uintptr_t>(mod);
			a_hi = a_lo + nt->OptionalHeader.SizeOfImage;
		}
	}

	// a_value is just behind a call instruction: call rel32 (E8), or call through a register or memory (FF /2)
	bool AfterCall(std::uintptr_t a_value)
	{
		__try {
			const auto* p = reinterpret_cast<const std::uint8_t*>(a_value);
			if (p[-5] == 0xE8) return true;
			if (p[-2] == 0xFF && (p[-1] & 0x38) == 0x10 && (p[-1] & 0xC0) == 0xC0) return true;   // call reg
			if (p[-2] == 0xFF && (p[-1] & 0xF8) == 0x10 && (p[-1] & 7) != 4 && (p[-1] & 7) != 5) return true;   // call [reg]
			if (p[-3] == 0xFF && (p[-2] & 0xF8) == 0x50) return true;   // call [reg+disp8]
			if (p[-3] == 0xFF && p[-2] == 0x14) return true;            // call [sib]
			if (p[-4] == 0xFF && p[-3] == 0x54) return true;            // call [sib+disp8]
			if (p[-6] == 0xFF && (p[-5] & 0xF8) == 0x90) return true;   // call [reg+disp32]
			if (p[-6] == 0xFF && p[-5] == 0x15) return true;            // call [abs32]
			if (p[-7] == 0xFF && p[-6] == 0x94) return true;            // call [sib+disp32]
			return false;
		} __except (EXCEPTION_EXECUTE_HANDLER) {
			return false;
		}
	}
}

namespace StackSampler
{
	bool Attach(DWORD a_threadId, std::uintptr_t a_stackTop, IsCodeFn a_isCode)
	{
		g_thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_QUERY_INFORMATION, FALSE, a_threadId);
		g_top = a_stackTop;
		g_isCode = a_isCode;
		Range(L"ntdll.dll", g_ntLo, g_ntHi);
		Range(L"win32u.dll", g_w32Lo, g_w32Hi);
		std::memset(g_copy, 0, sizeof(g_copy));  // touch the memory now, not while the thread is stopped
		return g_thread != nullptr;
	}

	bool Take(Shot& a_out)
	{
		a_out.count = 0;
		a_out.waiting = false;
		if (!g_thread) return false;

		static const double perUs = [] {
			LARGE_INTEGER f;
			QueryPerformanceFrequency(&f);
			return static_cast<double>(f.QuadPart) / 1e6;
		}();
		CONTEXT ctx{};
		ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
		std::size_t   len = 0;
		bool          got = false;
		LARGE_INTEGER t0, t1;

		QueryPerformanceCounter(&t0);
		if (SuspendThread(g_thread) == static_cast<DWORD>(-1)) return false;
		// ---- the thread is stopped: copy and nothing else ----
		if (GetThreadContext(g_thread, &ctx) && ctx.Esp < g_top) {
			len = (std::min)(kCopyBytes, static_cast<std::size_t>(g_top - ctx.Esp));
			got = SafeCopy(g_copy, reinterpret_cast<const void*>(static_cast<std::uintptr_t>(ctx.Esp)), len);
		}
		ResumeThread(g_thread);
		// ---- it runs again ----
		QueryPerformanceCounter(&t1);
		a_out.stoppedUs = static_cast<double>(t1.QuadPart - t0.QuadPart) / perUs;
		if (!got) return false;

		const std::uintptr_t eip = ctx.Eip;
		a_out.waiting = (eip >= g_ntLo && eip < g_ntHi) || (eip >= g_w32Lo && eip < g_w32Hi);
		a_out.frames[a_out.count++] = eip;
		const auto* words = reinterpret_cast<const std::uint32_t*>(g_copy);
		for (std::size_t i = 0; i < len / 4 && a_out.count < kMaxFrames; ++i) {
			const std::uintptr_t v = words[i];
			if (v < 0x10000 || !g_isCode || !g_isCode(v) || !AfterCall(v)) continue;
			a_out.frames[a_out.count++] = v;
		}
		return true;
	}
}

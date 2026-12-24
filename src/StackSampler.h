#pragma once
// Looks at what one thread is doing, from another thread (32-bit version, for Fallout New Vegas).
// The watched thread is only stopped while its registers and the top of its stack are copied (no memory requests, no
// locks, no files in that time). Working out the calls happens on the copy, after the thread runs again.
//
// 32-bit code has no unwind tables, so the call chain is found the way debuggers do without symbols: the stack copy is
// read for values that point just behind a call instruction in a loaded module (return addresses). The innermost
// entry (where the thread is now) is exact; older entries can include a left-over return address now and then.

#include <Windows.h>
#include <cstddef>
#include <cstdint>

namespace StackSampler
{
	constexpr std::size_t kMaxFrames = 96;

	struct Shot
	{
		std::uint64_t frames[kMaxFrames];  // innermost first
		std::size_t   count = 0;
		bool          waiting = false;     // the thread was inside Windows: waiting, sleeping, reading a file
		double        stoppedUs = 0.0;     // how long the thread was stopped
	};

	using IsCodeFn = bool (*)(std::uintptr_t a_address);   // inside a loaded module

	bool Attach(DWORD a_threadId, std::uintptr_t a_stackTop, IsCodeFn a_isCode);
	bool Take(Shot& a_out);                                // only from one thread at a time
}

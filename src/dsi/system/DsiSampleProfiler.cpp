// Debug-only sampling profiler for the DS build. Compiled to nothing unless
// DSI_SAMPLE_PROFILE is defined (tools/ds/build.sh EXTRA_DEFINES=-DDSI_SAMPLE_PROFILE=1;
// a value above 1 is the number of frames between dumps instead of 1800).
//
// A hardware timer interrupts about a thousand times a second and notes where
// the program was. Every 1800 frames the busiest addresses go to debug.log;
// tools/ds/prof.sh turns those into function names and percentages. Unlike the
// per-phase timers this needs no guess about where to put the stopwatch, and
// it runs the same on a real DS as in an emulator.
#if defined(DSI_PLATFORM) && defined(DSI_SAMPLE_PROFILE)

#include "platform/Log.h"
#include "dsi/DsiEarlyInit.h"

#include <nds.h>

extern "C" {
extern char __sp_irq[]; // linker: where the IRQ stack starts (it grows down)
extern char __sp_usr[]; // and the program's own
extern char __text_start[], __text_end[];
}

namespace
{
// Main RAM code in 256-byte buckets: 2 MB of address space, 16 KB of counters.
constexpr unsigned kBucketShift = 8;
constexpr unsigned kBuckets = 0x200000u >> kBucketShift;
constexpr unsigned kTop = 48;

u16 g_hist[kBuckets];
u32 g_total = 0, g_bios = 0, g_itcm = 0, g_elsewhere = 0;

// Who was calling: every word on the interrupted stack that could be a return
// address into the program counts once for the code it points at. Stale words
// left by earlier calls count too, so this over-reports a little, but it is
// what tells whose behalf memcpy or the soft-float routines were running on.
constexpr unsigned kCallerShift = 7;
constexpr unsigned kCallerBuckets = 0x200000u >> kCallerShift;
constexpr unsigned kCallerTop = 70;
constexpr unsigned kStackWords = 320;
u16 g_callers[kCallerBuckets];
u16 g_callerStamp[kCallerBuckets];
u16 g_stamp = 0;

void countCallers(const u32* sp, u32 lr)
{
	if (++g_stamp == 0)
		g_stamp = 1;
	const u32 limit = static_cast<u32>(__text_end - __text_start);
	auto count = [&](u32 word)
	{
		const u32 offset = (word & ~1u) - reinterpret_cast<u32>(__text_start);
		if (offset >= limit)
			return;
		const u32 bucket = ((word & ~1u) - 0x02000000u) >> kCallerShift;
		if (bucket >= kCallerBuckets || g_callerStamp[bucket] == g_stamp)
			return;
		g_callerStamp[bucket] = g_stamp;
		if (g_callers[bucket] != 0xFFFF)
			++g_callers[bucket];
	};
	count(lr);
	const u32* end = reinterpret_cast<const u32*>(__sp_usr);
	if (end > sp + kStackWords || end < sp)
		end = sp + kStackWords;
	for (; sp < end; ++sp)
		count(*sp);
}

// Profiling one part of the frame: once dsiSampleProfileGate() has been
// called at all, only samples taken while the gate is open are counted.
volatile bool g_gateUsed = false, g_gateOpen = false;

void onSample(u32 interruptedLr, const u32* interruptedSp)
{
	if (g_gateUsed && !g_gateOpen)
		return;
	countCallers(interruptedSp, interruptedLr);
	// The BIOS IRQ entry pushes r0-r3, r12 and lr onto the IRQ stack before
	// anything else, so the word just under the stack's start is the
	// interrupted code's return address (its pc + 4).
	const u32 pc = *(reinterpret_cast<const u32*>(__sp_irq) - 1) - 4u;
	++g_total;
	const u32 offset = pc - 0x02000000u;
	if (offset < (kBuckets << kBucketShift))
	{
		u16& slot = g_hist[offset >> kBucketShift];
		if (slot != 0xFFFF)
			++slot;
	}
	else if (pc >= 0xFFFF0000u)
		++g_bios; // waiting for vertical blank, or a BIOS divide/sqrt
	else if ((pc >> 24) == 0x01u)
		++g_itcm;
	else
		++g_elsewhere;
}
}

// libnds calls an interrupt's handler on the program's own stack, having
// pushed two words there, the second being the interrupted code's lr.
extern "C" void dsiSampleProfileTick(u32 interruptedLr, const u32* interruptedSp)
{
	onSample(interruptedLr, interruptedSp);
}

__attribute__((naked, target("arm"))) static void onSampleEntry()
{
	__asm__("ldr r0, [sp, #4]\n"
	        "add r1, sp, #8\n"
	        "b dsiSampleProfileTick\n");
}

void dsiSampleProfileGate(bool open)
{
	g_gateUsed = true;
	g_gateOpen = open;
}

void dsiSampleProfileStart()
{
	timerStart(3, ClockDivider_64, TIMER_FREQ_64(1009), onSampleEntry);
}

// Logs the busiest buckets since the last call and starts over.
void dsiSampleProfileDump()
{
	const int saved = enterCriticalSection();
	const u32 total = g_total, bios = g_bios, itcm = g_itcm, elsewhere = g_elsewhere;
	u32 topAddress[kTop];
	u16 topCount[kTop];
	unsigned found = 0;
	for (unsigned pick = 0; pick < kTop; ++pick)
	{
		unsigned best = 0;
		for (unsigned b = 1; b < kBuckets; ++b)
			if (g_hist[b] > g_hist[best])
				best = b;
		if (g_hist[best] == 0)
			break;
		topAddress[found] = 0x02000000u + (best << kBucketShift);
		topCount[found++] = g_hist[best];
		g_hist[best] = 0;
	}
	for (unsigned b = 0; b < kBuckets; ++b)
		g_hist[b] = 0;
	u32 callerAddress[kCallerTop];
	u16 callerCount[kCallerTop];
	unsigned callersFound = 0;
	for (unsigned pick = 0; pick < kCallerTop; ++pick)
	{
		unsigned best = 0;
		for (unsigned b = 1; b < kCallerBuckets; ++b)
			if (g_callers[b] > g_callers[best])
				best = b;
		if (g_callers[best] == 0)
			break;
		callerAddress[callersFound] = 0x02000000u + (best << kCallerShift);
		callerCount[callersFound++] = g_callers[best];
		g_callers[best] = 0;
	}
	for (unsigned b = 0; b < kCallerBuckets; ++b)
		g_callers[b] = 0;
	g_total = g_bios = g_itcm = g_elsewhere = 0;
	leaveCriticalSection(saved);

	MC_LOG_INFO("prof", "samples=%lu bios=%lu itcm=%lu elsewhere=%lu\n", (unsigned long)total,
		(unsigned long)bios, (unsigned long)itcm, (unsigned long)elsewhere);
	for (unsigned i = 0; i < found; ++i)
		MC_LOG_INFO("prof", "at %08lx %u\n", (unsigned long)topAddress[i], (unsigned)topCount[i]);
	for (unsigned i = 0; i < callersFound; ++i)
		MC_LOG_INFO("prof", "in %08lx %u\n", (unsigned long)callerAddress[i], (unsigned)callerCount[i]);
}

#else

void dsiSampleProfileStart() {}
void dsiSampleProfileDump() {}
void dsiSampleProfileGate(bool) {}

#endif

// Debug-only allocation tracer for the DS build. Compiled to nothing unless
// DSI_ALLOC_TRACE is defined (make ALLOC_TRACE=<min bytes>, see Makefile.game,
// which also adds the --wrap linker flags this relies on).
//
// Logs every allocation of at least DSI_ALLOC_TRACE bytes with the address of
// the code that asked for it, so "who took the heap" can be answered from
// debug.log with addr2line instead of by guessing. operator new is replaced as
// well as malloc: otherwise every C++ allocation would report libstdc++'s own
// operator new as its caller.
#if defined(DSI_PLATFORM) && defined(DSI_ALLOC_TRACE)

#include "platform/Log.h"
#include "dsi/DsiEarlyInit.h"

#include <cstddef>
#include <cstdlib>
#include <new>

extern "C" {
void* __real_malloc(std::size_t);
void* __real_calloc(std::size_t, std::size_t);
void* __real_realloc(void*, std::size_t);
void* __real_memalign(std::size_t, std::size_t);
void __real_free(void*);
extern char __bss_start__[]; // linker: everything below it in main RAM is code or constants
}

// Records are buffered here and written out later by dsiAllocTraceFlush(),
// never logged from inside the allocator: the log sink itself allocates (and
// takes stdio's lock) while committing a line, so logging from malloc
// deadlocked the single game thread on its own lock.
namespace
{
struct Record
{
	const char* kind;
	unsigned bytes;
	void* caller;
	unsigned heapKb;
	// Further up the call chain: words found on the stack that look like
	// Thumb return addresses. Not a real unwind (stale slots show up too), but
	// the immediate caller of a big allocation is usually std::vector, which
	// says nothing about whose vector it is.
	unsigned stack[12];
};
constexpr int kMaxRecords = 256;
Record g_records[kMaxRecords];
int g_recordCount = 0;
unsigned g_dropped = 0;

// Per-caller totals since the last dsiAllocTraceHistogram(): answers "what
// allocated the 900 KB between these two checkpoints" when it was thousands of
// small allocations and no single one crosses the record threshold above.
struct CallerTotal
{
	void* caller;
	unsigned bytes;
	unsigned count;
};
constexpr int kCallerSlots = 2048; // power of two
CallerTotal g_callers[kCallerSlots];

void tally(std::size_t bytes, void* caller)
{
	unsigned s = ((unsigned)(std::size_t)caller * 2654435761u) >> 21; // top 11 bits
	for (int probe = 0; probe < kCallerSlots; ++probe, s = (s + 1) & (kCallerSlots - 1))
	{
		if (g_callers[s].caller == caller || g_callers[s].caller == nullptr)
		{
			g_callers[s].caller = caller;
			g_callers[s].bytes += (unsigned)bytes;
			g_callers[s].count += 1;
			return;
		}
	}
}

// What is on the heap right now, as opposed to who allocated since a
// checkpoint: every live block of at least kLiveMinBytes, with the same
// rough call chain the records carry. dsiAllocTraceLive() dumps it.
struct Live
{
	void* p;
	unsigned bytes;
	unsigned who[4];
};
constexpr unsigned kLiveMinBytes = 1536;
constexpr int kLiveSlots = 1024; // power of two
Live g_live[kLiveSlots];
unsigned g_liveMissed = 0;

unsigned liveSlot(void* p) { return (((unsigned)(std::size_t)p >> 3) * 2654435761u) >> 22; } // top 10 bits

void liveAdd(void* p, std::size_t bytes, void* caller)
{
	if (!p || bytes < kLiveMinBytes)
		return;
	unsigned s = liveSlot(p);
	for (int probe = 0; probe < kLiveSlots; ++probe, s = (s + 1) & (kLiveSlots - 1))
	{
		if (g_live[s].p)
			continue;
		Live& l = g_live[s];
		l.p = p;
		l.bytes = (unsigned)bytes;
		l.who[0] = (unsigned)(std::size_t)caller;
		l.who[1] = l.who[2] = l.who[3] = 0;
		volatile unsigned marker = 0;
		const unsigned* sp = (const unsigned*)&marker;
		unsigned last = l.who[0];
		for (int i = 0, found = 1; i < 500 && found < 4; ++i)
		{
			const unsigned w = sp[i];
			if ((w & 1u) && w >= 0x02000000u && w < (unsigned)(std::size_t)__bss_start__ && w != last)
			{
				// skip the allocator's own frames and anything already seen
				if (w == l.who[0] || w == l.who[1] || w == l.who[2])
					continue;
				l.who[found++] = w;
				last = w;
			}
		}
		return;
	}
	++g_liveMissed;
}

void liveRemove(void* p)
{
	if (!p)
		return;
	unsigned s = liveSlot(p);
	for (int probe = 0; probe < kLiveSlots; ++probe, s = (s + 1) & (kLiveSlots - 1))
	{
		if (!g_live[s].p)
			return;
		if (g_live[s].p != p)
			continue;
		// Backward-shift deletion keeps every remaining entry reachable.
		unsigned hole = s;
		for (unsigned next = (hole + 1) & (kLiveSlots - 1); g_live[next].p; next = (next + 1) & (kLiveSlots - 1))
		{
			const unsigned home = liveSlot(g_live[next].p);
			const bool between = hole <= next ? (home > hole && home <= next) : (home > hole || home <= next);
			if (!between)
			{
				g_live[hole] = g_live[next];
				hole = next;
			}
		}
		g_live[hole].p = nullptr;
		return;
	}
}

// Who holds the heap right now, down to the smallest allocation: every block
// carries an 8-byte header naming the code that asked for it (and that code's
// caller, since "std::string" or "operator new" on its own says nothing), and
// each such pair has a running total. dsiAllocTraceHolders() lists the
// largest. The headers cost 8 bytes a block, so a trace build has less heap
// than a normal one; memalign blocks are not counted.
struct Holder
{
	unsigned caller, parent;
	unsigned bytes, count;
};
constexpr int kHolderSlots = 4096; // power of two (the hashes below keep 12 bits)
Holder g_holders[kHolderSlots];
struct Header
{
	unsigned short slot;
	unsigned short magic;
	unsigned bytes;
};
constexpr unsigned short kMagic = 0xA11Cu;

unsigned holderSlot(void* caller)
{
	// The first return address further up the stack that is not the caller's.
	volatile unsigned marker = 0;
	const unsigned* sp = (const unsigned*)&marker;
	const unsigned self = (unsigned)(std::size_t)caller;
	unsigned parent = 0;
	for (int i = 0, seen = 0; i < 160; ++i)
	{
		const unsigned w = sp[i];
		if ((w & 1u) && w >= 0x02000000u && w < (unsigned)(std::size_t)__bss_start__ && w != self && ++seen > 2)
		{
			parent = w;
			break;
		}
	}
	// One total per pair while there is room for that, then one per caller:
	// a string or vector allocation has thousands of different parents.
	unsigned s = ((self ^ (parent * 31u)) * 2654435761u) >> 20;
	for (int probe = 0; probe < 24; ++probe, s = (s + 1) & (kHolderSlots - 1))
	{
		if (g_holders[s].caller == 0 || (g_holders[s].caller == self && g_holders[s].parent == parent))
		{
			g_holders[s].caller = self;
			g_holders[s].parent = parent;
			return s;
		}
	}
	s = (self * 2654435761u) >> 20;
	for (int probe = 0; probe < kHolderSlots; ++probe, s = (s + 1) & (kHolderSlots - 1))
	{
		if (g_holders[s].caller == 0 || (g_holders[s].caller == self && g_holders[s].parent == 1u))
		{
			g_holders[s].caller = self;
			g_holders[s].parent = 1u; // "anyone"
			return s;
		}
	}
	return 0;
}

void* tag(void* base, std::size_t bytes, void* caller)
{
	if (!base)
		return nullptr;
	Header* h = (Header*)base;
	h->slot = (unsigned short)holderSlot(caller);
	h->magic = kMagic;
	h->bytes = (unsigned)bytes;
	g_holders[h->slot].bytes += (unsigned)bytes + 16u; // with its header and malloc's own
	g_holders[h->slot].count += 1;
	return h + 1;
}

// The block's real start, its total given back; null if it carries no header.
void* untag(void* p)
{
	Header* h = (Header*)p - 1;
	if (h->magic != kMagic || h->slot >= kHolderSlots)
		return nullptr;
	g_holders[h->slot].bytes -= h->bytes + 16u;
	g_holders[h->slot].count -= 1;
	h->magic = 0;
	return h;
}

void trace(const char* kind, std::size_t bytes, void* result, void* caller)
{
	liveAdd(result, bytes, caller);
	tally(bytes, caller);
	if (bytes < (std::size_t)(DSI_ALLOC_TRACE))
		return;
	if (g_recordCount >= kMaxRecords)
	{
		++g_dropped;
		return;
	}
	Record& r = g_records[g_recordCount++];
	r = Record{kind, (unsigned)bytes, caller, (unsigned)(dsiGetHeapLive() / 1024u), {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0}};
	volatile unsigned marker = 0;
	const unsigned* sp = (const unsigned*)&marker;
	int found = 0;
	unsigned last = (unsigned)(std::size_t)caller;
	for (int i = 0; i < 900 && found < 12; ++i)
	{
		const unsigned w = sp[i];
		if ((w & 1u) && w >= 0x02000000u && w < (unsigned)(std::size_t)__bss_start__ && w != last)
		{
			r.stack[found++] = w;
			last = w;
		}
	}
}
}

void dsiAllocTraceFlush()
{
	static bool flushing = false;
	if (flushing)
		return;
	flushing = true;
	// Entries appended while this loop logs are picked up by the loop itself.
	for (int i = 0; i < g_recordCount; ++i)
	{
		const Record r = g_records[i];
		MC_LOG_INFO("alloc", "%s %u -> 0 from %p heap=%uKB st=%x,%x,%x,%x,%x,%x,%x,%x,%x,%x,%x,%x\n", r.kind, r.bytes, r.caller, r.heapKb,
			r.stack[0], r.stack[1], r.stack[2], r.stack[3], r.stack[4], r.stack[5], r.stack[6], r.stack[7], r.stack[8], r.stack[9], r.stack[10], r.stack[11]);
	}
	if (g_dropped)
		MC_LOG_INFO("alloc", "(%u records dropped)\n", g_dropped);
	g_recordCount = 0;
	g_dropped = 0;
	flushing = false;
}

void dsiAllocTraceLive()
{
	unsigned total = 0, count = 0;
	for (int i = 0; i < kLiveSlots; ++i)
	{
		const Live l = g_live[i]; // copied: logging allocates
		if (!l.p)
			continue;
		total += l.bytes;
		++count;
		MC_LOG_INFO("alloc", "live %u %x,%x,%x,%x\n", l.bytes, l.who[0], l.who[1], l.who[2], l.who[3]);
	}
	MC_LOG_INFO("alloc", "live total %u bytes in %u blocks of %u+ bytes (%u untracked)\n",
		total, count, kLiveMinBytes, g_liveMissed);
}

void dsiAllocTraceHistogram()
{
	for (int rank = 0; rank < 24; ++rank)
	{
		int best = -1;
		for (int i = 0; i < kCallerSlots; ++i)
			if (g_callers[i].caller && (best < 0 || g_callers[i].bytes > g_callers[best].bytes))
				best = i;
		if (best < 0 || g_callers[best].bytes < 2048)
			break;
		const CallerTotal t = g_callers[best];
		g_callers[best].bytes = 0;
		MC_LOG_INFO("alloc", "top %u bytes in %u allocs from %p\n", t.bytes, t.count, t.caller);
	}
	for (int i = 0; i < kCallerSlots; ++i)
		g_callers[i] = CallerTotal{nullptr, 0, 0};
}

extern "C" {

void* __wrap_malloc(std::size_t n)
{
	void* p = tag(__real_malloc(n + sizeof(Header)), n, __builtin_return_address(0));
	trace("malloc", n, p, __builtin_return_address(0));
	return p;
}

void* __wrap_calloc(std::size_t a, std::size_t b)
{
	void* p = tag(__real_calloc(1, a * b + sizeof(Header)), a * b, __builtin_return_address(0));
	trace("calloc", a * b, p, __builtin_return_address(0));
	return p;
}

void __wrap_free(void* p)
{
	if (!p)
		return;
	liveRemove(p);
	void* base = untag(p);
	__real_free(base ? base : p);
}

void* __wrap_realloc(void* old, std::size_t n)
{
	if (!old)
	{
		void* p = tag(__real_malloc(n + sizeof(Header)), n, __builtin_return_address(0));
		trace("realloc", n, p, __builtin_return_address(0));
		return p;
	}
	if (n == 0)
	{
		__wrap_free(old);
		return nullptr;
	}
	Header* h = (Header*)old - 1;
	if (h->magic != kMagic)
		return __real_realloc(old, n); // a memalign block
	const Header was = *h;
	void* base = __real_realloc(h, n + sizeof(Header));
	if (!base)
		return nullptr; // the old block stands, header and totals with it
	liveRemove(old);
	g_holders[was.slot].bytes -= was.bytes + 16u;
	g_holders[was.slot].count -= 1;
	void* p = tag(base, n, __builtin_return_address(0));
	trace("realloc", n, p, __builtin_return_address(0));
	return p;
}

void* __wrap_memalign(std::size_t al, std::size_t n)
{
	void* p = __real_memalign(al, n);
	trace("memalign", n, p, __builtin_return_address(0));
	return p;
}

}

static void* tracedNew(std::size_t n, void* caller)
{
	for (;;)
	{
		void* p = tag(__real_malloc((n ? n : 1) + sizeof(Header)), n, caller);
		if (p)
		{
			trace("new", n, p, caller);
			return p;
		}
		trace("new-FAILED", n, nullptr, caller);
		std::new_handler h = std::get_new_handler();
		if (!h)
			throw std::bad_alloc();
		h();
	}
}

// The four operator new forms are intercepted with the linker's --wrap (see
// Makefile.game) under their mangled names rather than by defining replacement
// operators: libstdc++'s own operator new[] calls operator new, so a plain
// replacement reports "operator new[]" as the caller of every array.
extern "C" {
void* __wrap__Znwj(std::size_t n) { return tracedNew(n, __builtin_return_address(0)); }
void* __wrap__Znaj(std::size_t n) { return tracedNew(n, __builtin_return_address(0)); }
void* __wrap__ZnwjRKSt9nothrow_t(std::size_t n, const std::nothrow_t&)
{
	void* p = tag(__real_malloc((n ? n : 1) + sizeof(Header)), n, __builtin_return_address(0));
	trace(p ? "new" : "new-FAILED", n, p, __builtin_return_address(0));
	return p;
}
void* __wrap__ZnajRKSt9nothrow_t(std::size_t n, const std::nothrow_t&)
{
	void* p = tag(__real_malloc((n ? n : 1) + sizeof(Header)), n, __builtin_return_address(0));
	trace(p ? "new" : "new-FAILED", n, p, __builtin_return_address(0));
	return p;
}
}

void dsiAllocTraceHolders()
{
	// Copied out before anything is logged: logging allocates. Everything of
	// 200 bytes or more is listed, largest first; tools/ds/trace.sh adds the
	// names and tools/ds/holders.sh sums them by function.
	static Holder top[700];
	static bool taken[kHolderSlots];
	int found = 0;
	unsigned total = 0, blocks = 0;
	for (int i = 0; i < kHolderSlots; ++i)
	{
		taken[i] = false;
		total += g_holders[i].bytes;
		blocks += g_holders[i].count;
	}
	for (int rank = 0; rank < 700; ++rank)
	{
		int best = -1;
		for (int i = 0; i < kHolderSlots; ++i)
			if (!taken[i] && g_holders[i].count && (best < 0 || g_holders[i].bytes > g_holders[best].bytes))
				best = i;
		if (best < 0 || g_holders[best].bytes < 200)
			break;
		taken[best] = true;
		top[found++] = g_holders[best];
	}
	MC_LOG_INFO("alloc", "holders: %u bytes in %u blocks\n", total, blocks);
	for (int i = 0; i < found; ++i)
		MC_LOG_INFO("alloc", "held %u bytes in %u blocks by %x,%x\n", top[i].bytes, top[i].count, top[i].caller, top[i].parent);
	MC_LOG_INFO("alloc", "holders end\n");
}

#else

#ifdef DSI_PLATFORM
void dsiAllocTraceFlush() {}
void dsiAllocTraceHistogram() {}
void dsiAllocTraceLive() {}
void dsiAllocTraceHolders() {}
#endif

#endif

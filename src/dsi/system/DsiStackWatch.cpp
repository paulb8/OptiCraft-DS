#ifdef DSI_PLATFORM

// How much of the stack the game has ever used.
//
// The DS gives the game 16 KB of fast memory for its stack and the handful of
// lookup tables kept there (Block's opaque-cube tables, MathHelper's sine
// table); the tables lie at the bottom, so a call chain that goes too deep
// writes over them without any other sign. A corrupt sine table is how one
// cow came by a speed of 1e35 and froze the game in its collision check.
//
// The unused part is painted with a pattern at start, and the heartbeat line
// reports how far down the pattern has been written over. Interrupt handlers
// run on this same stack (libnds calls them in system mode), so what they
// use on top of the interrupted code is counted too.

#include "dsi/DsiEarlyInit.h"

#include <nds.h>

extern "C" char __sbss_end[], __sp_usr[];

namespace
{
constexpr unsigned kPattern = 0xC5A55AC5u;
bool g_painted = false;
}

void dsiStackWatchStart()
{
	unsigned marker = 0;
	unsigned* word = reinterpret_cast<unsigned*>(__sbss_end);
	// Stops well short of the caller's own frame.
	unsigned* const end = &marker - 64;
	for (; word < end; ++word)
		*word = kPattern;
	g_painted = true;
}

unsigned dsiStackSizeBytes()
{
	return static_cast<unsigned>(__sp_usr - __sbss_end);
}

unsigned dsiStackUsedBytes()
{
	if (!g_painted)
		return 0;
	const unsigned* word = reinterpret_cast<const unsigned*>(__sbss_end);
	const unsigned* const top = reinterpret_cast<const unsigned*>(__sp_usr);
	while (word < top && *word == kPattern)
		++word;
	return static_cast<unsigned>(reinterpret_cast<const char*>(top) - reinterpret_cast<const char*>(word));
}

#endif // DSI_PLATFORM

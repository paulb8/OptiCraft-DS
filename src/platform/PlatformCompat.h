#pragma once

#include <cstdint>
#include <chrono>

#if defined(PS2_PLATFORM) || defined(WII_PLATFORM) || defined(DSI_PLATFORM)
#include "pc/lwjgl/Mouse.h"
#include "pc/lwjgl/Display.h"
#endif
#if defined(DSI_PLATFORM)
// system_counter.h is BlocksDS's hardware-timer-backed tick counter; see
// getMonotonicMicros() below for why that matters over std::chrono on a
// toolchain this new.
#include <nds/system_counter.h>
// libnds' ready-made ITCM/DTCM placement attributes (ndstypes.h). The
// ARM946E-S does have small I/D caches, but ITCM/DTCM are a separate,
// smaller (32KB/16KB total, shared with the stack and whatever the runtime
// already claims) memory wired directly into the core: a fetch from there
// never competes for cache lines with anything else and never misses, unlike
// main RAM. Only worth it for something both tiny and called constantly;
// see PLATFORM_FAST_CODE/PLATFORM_FAST_RODATA's own call sites for what
// qualified. A size that doesn't fit is a build-time linker error on this
// toolchain, not a runtime corruption, so this is self-checking.
#include <nds/ndstypes.h>
#define PLATFORM_FAST_CODE   ITCM_CODE
#define PLATFORM_FAST_RODATA DTCM_BSS
#elif !defined(PS2_PLATFORM) && !defined(WII_PLATFORM)
#include <SDL.h>
#endif

#ifndef PLATFORM_FAST_CODE
#define PLATFORM_FAST_CODE
#endif
#ifndef PLATFORM_FAST_RODATA
#define PLATFORM_FAST_RODATA
#endif

#ifdef WII_PLATFORM
#include <ogc/lwp_watchdog.h>
#include <unistd.h>
#endif

#ifdef PS2_PLATFORM
#include "ps2/system/Ps2Clock.h"
#endif

// Small platform layer for code that is shared by PC and the console ports.
// Keep direct SDL calls inside this file or inside src/pc only.
namespace PlatformCompat
{
inline uint32_t getTicks()
{
#if defined(WII_PLATFORM)
    // libogc's timebase rather than std::chrono. On this toolchain the chrono
    // clocks go through newlib's gettimeofday, which is only as good as whatever
    // backend is wired up; gettime() reads the Broadway's timebase register
    // directly and is what every other libogc timing path uses.
    return static_cast<uint32_t>(ticks_to_millisecs(gettime()));
#elif defined(PS2_PLATFORM)
    using namespace std::chrono;
    return static_cast<uint32_t>(duration_cast<milliseconds>(steady_clock::now().time_since_epoch()).count());
#elif defined(DSI_PLATFORM)
    // See getMonotonicMicros() below for why this reads the hardware tick
    // counter rather than std::chrono on this toolchain.
    //
    // The tick count is taken whole, not cut to 32 bits first as libnds's own
    // helper does: at 523655 ticks a second that wrapped the game's clock
    // back to zero after 2 hours 17 minutes of play. And the conversion is a
    // multiplication by 1000/523655 in 32.32 fixed point, because the 64-bit
    // division it replaces is a long software routine on this CPU and this
    // is read several times a frame.
    static_assert(BUS_CLOCK / 64 == 523655, "the constants here are for that tick rate");
    const uint64_t ticks = systemCounterGetTicks();
    const uint32_t high = static_cast<uint32_t>(ticks >> 32), low = static_cast<uint32_t>(ticks);
    return static_cast<uint32_t>(static_cast<uint64_t>(high) * 8201903u + ((static_cast<uint64_t>(low) * 8201903u) >> 32));
#else
    return SDL_GetTicks();
#endif
}

// Monotonic microseconds, for measuring how long something took.
//
// Separate from getTicks() because a millisecond is too coarse to spend a
// per-frame budget against: PLATFORM_CHUNK_BUILD_BUDGET_MS is single digits, so
// a millisecond clock quantises every measurement to 0 or 1 and the budget
// either never fires or fires after one section.
//
// Separate from System::nanoTime() because that goes through
// std::chrono::high_resolution_clock, which on these toolchains is only as good
// as whatever newlib has wired to gettimeofday -- and on the PS2 it can sit at a
// constant forever (see the boot-time USABLE/DEAD probe). A budget that reads a
// dead clock silently becomes no budget at all, so the console paths read the
// hardware timer they know is alive.
//
// The PS2 branch was missing until now: the comment above claimed both consoles
// read hardware, but only the Wii did, and this fell through to std::chrono ->
// newlib -- a five-call-deep chain (see Ps2Clock.h) charged twice per renderer
// update by RenderGlobal's MeshBudget, which is measuring milliseconds.
inline uint64_t getMonotonicMicros()
{
#if defined(WII_PLATFORM)
    return static_cast<uint64_t>(ticks_to_microsecs(gettime()));
#elif defined(PS2_PLATFORM)
    return static_cast<uint64_t>(ps2_ee_micros());
#elif defined(DSI_PLATFORM)
    // systemCounterTicksToUsec() only takes a u32, which would wrap this
    // every ~2 hours of uptime; doing the same conversion
    // (nds/system_counter.h's own formula) on the full 64-bit tick count
    // instead avoids that for a value this function promises is monotonic
    // for as long as the game runs.
    //
    // Without a division: a tick is 1.9096... microseconds, so the answer is
    // the ticks plus 0.9096... of them, that fraction in 0.32 fixed point.
    // The 64-bit divide this replaces showed up as 2.5% of all CPU time, since
    // every budget check and every profiler bracket reads this clock. Exact to
    // a microsecond in two hours, and never runs backwards.
    const uint64_t ticks = systemCounterGetTicks();
    const uint32_t high = static_cast<uint32_t>(ticks >> 32), low = static_cast<uint32_t>(ticks);
    return ticks + static_cast<uint64_t>(high) * 0xe8df19f5u + ((static_cast<uint64_t>(low) * 0xe8df19f5u) >> 32);
#else
    using namespace std::chrono;
    return static_cast<uint64_t>(duration_cast<microseconds>(steady_clock::now().time_since_epoch()).count());
#endif
}

inline void delay(uint32_t ms)
{
#if defined(WII_PLATFORM)
    // Real sleep: unlike the PS2 path this one yields to libogc's scheduler, so
    // the audio and USB threads keep running while the main loop waits.
    if (ms) usleep(ms * 1000u);
#elif defined(PS2_PLATFORM)
    // The PS2 main loop is already synced by the GS flip. Do not busy-wait here.
    (void)ms;
#elif defined(DSI_PLATFORM)
    // No frame-pacing design exists yet for DSi (see the not-yet-written
    // Display/main bootstrap) to say whether the main loop is already
    // synced by something else the way PS2's is; a busy/blocking wait here
    // would just be guessed at, so this stays a no-op until that exists.
    (void)ms;
#else
    SDL_Delay(ms);
#endif
}

inline void setSmoothInputThreadPriority(bool enabled)
{
#if defined(PS2_PLATFORM) || defined(WII_PLATFORM) || defined(DSI_PLATFORM)
    // C6's Smooth Input is a JVM main-thread priority tweak. The console ports
    // have different scheduler/audio/input constraints, so changing their main
    // thread priority here would be a new platform policy rather than a faithful
    // translation of the desktop optimization.
    (void)enabled;
#else
    // Java C6 uses priority 10 normally and priority 5 with Smooth Input. SDL's
    // closest portable mapping is HIGH -> NORMAL. Cache the setting so the OS
    // priority API is touched only when the option changes, not every frame.
    static int appliedState = -1;
    const int requestedState = enabled ? 1 : 0;
    if (appliedState == requestedState)
        return;

    SDL_SetThreadPriority(enabled ? SDL_THREAD_PRIORITY_NORMAL : SDL_THREAD_PRIORITY_HIGH);
    appliedState = requestedState;
#endif
}

inline void getMouseState(int *x, int *y)
{
#if defined(PS2_PLATFORM) || defined(WII_PLATFORM) || defined(DSI_PLATFORM)
    // LWJGL Mouse::getY() is bottom-left origin. SDL_GetMouseState() is
    // top-left origin, and shared GUI code expects that here. DSi's touch
    // screen (InputBackend_DSI.cpp's dsiUpdateMenuPointer()) already
    // pre-flips into the same bottom-left convention when it pushes a touch
    // position, exactly like PS2's stick-driven cursor and Wii's IR pointer
    // do, so this one shared read applies to all three.
    if (x) *x = lwjgl::Mouse::getX();
    if (y) *y = lwjgl::Display::getHeight() - lwjgl::Mouse::getY() - 1;
#else
    SDL_GetMouseState(x, y);
#endif
}
}

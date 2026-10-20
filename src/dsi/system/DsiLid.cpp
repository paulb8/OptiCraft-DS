#ifdef DSI_PLATFORM

// The lid and sleep.
//
// Left to itself libnds puts the console to sleep a moment after the lid is
// shut, wherever the game happens to be. Sleep is held back here instead
// (disableSleep) until the game says it is ready: paused and saved, since a
// battery that runs flat in sleep takes everything unsaved with it. See
// Minecraft::dsiLidTick() for the game's side.

#include "dsi/DsiEarlyInit.h"

#include <nds.h>

void dsiLidStart()
{
	disableSleep();
}

bool dsiLidClosed()
{
	// Read by Display_dsi.cpp's scanKeys() once a frame.
	return (keysHeld() & KEY_LID) != 0;
}

void dsiLidAllowSleep(bool allow)
{
	if (allow)
		enableSleep(); // the ARM7 sleeps as soon as it sees the lid still shut
	else
		disableSleep();
}

void dsiLidBacklights(bool on)
{
	const u32 both = PM_BACKLIGHT_TOP | PM_BACKLIGHT_BOTTOM;
	if (on)
		powerOn(both);
	else
		powerOff(both);
}

#endif // DSI_PLATFORM

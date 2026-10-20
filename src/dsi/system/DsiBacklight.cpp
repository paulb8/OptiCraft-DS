#include "DsiBacklight.h"

#include <nds.h>

void dsiSetBacklight(int level)
{
	if (level < 1 || level > 4)
		return;
	// libnds counts 1 to 5, where a DS Lite's four steps are 2 to 5 and a DSi
	// has all five.
	systemSetBacklightLevel(static_cast<u32>(level + 1));
}

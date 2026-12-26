#include "platform/RenderTerrainStaging.h"
#include "platform/PlatformTuning.h"

#include <cassert>

int main()
{
#if PLATFORM_PI
    assert(PLATFORM_MESH_STAGING_SLOTS == 1);
    assert(renderTerrainStagingSlotsInUse() == 0);
    assert(renderTerrainStagingHasFreeSlot());

    const int first = renderTerrainStagingAcquire();
    assert(first >= 0);
    assert(renderTerrainStagingSlotsInUse() == 1);
    assert(!renderTerrainStagingHasFreeSlot());
    assert(renderTerrainStagingAcquire() == RENDER_TERRAIN_STAGING_INVALID_SLOT);

    renderTerrainStagingRelease(first);
    assert(renderTerrainStagingSlotsInUse() == 0);
    assert(renderTerrainStagingHasFreeSlot());
    const int reused = renderTerrainStagingAcquire();
    assert(reused == first);

    renderTerrainStagingRelease(reused);
    assert(renderTerrainStagingSlotsInUse() == 0);
    assert(renderTerrainStagingHasFreeSlot());
    renderTerrainStagingRelease(RENDER_TERRAIN_STAGING_INVALID_SLOT);
#endif
    return 0;
}

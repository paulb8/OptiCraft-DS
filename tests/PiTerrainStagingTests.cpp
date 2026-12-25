#include "platform/RenderTerrainStaging.h"
#include "platform/PlatformTuning.h"

#include <cassert>

int main()
{
#if PLATFORM_PI
    assert(PLATFORM_MESH_STAGING_SLOTS == 2);
    assert(renderTerrainStagingSlotsInUse() == 0);
    assert(renderTerrainStagingHasFreeSlot());

    const int first = renderTerrainStagingAcquire();
    const int second = renderTerrainStagingAcquire();
    assert(first >= 0);
    assert(second >= 0);
    assert(first != second);
    assert(renderTerrainStagingSlotsInUse() == 2);
    assert(!renderTerrainStagingHasFreeSlot());
    assert(renderTerrainStagingAcquire() == RENDER_TERRAIN_STAGING_INVALID_SLOT);

    renderTerrainStagingRelease(first);
    assert(renderTerrainStagingSlotsInUse() == 1);
    assert(renderTerrainStagingHasFreeSlot());
    const int reused = renderTerrainStagingAcquire();
    assert(reused == first);

    renderTerrainStagingRelease(second);
    renderTerrainStagingRelease(reused);
    assert(renderTerrainStagingSlotsInUse() == 0);
    assert(renderTerrainStagingHasFreeSlot());
    renderTerrainStagingRelease(RENDER_TERRAIN_STAGING_INVALID_SLOT);
#endif
    return 0;
}

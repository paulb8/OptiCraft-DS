#include "platform/RenderTerrainStaging.h"
#include "platform/PlatformConfig.h"

#if PLATFORM_PS2
#include "ps2/render/Ps2MeshStagingPool.h"
#endif
#if PLATFORM_DSI || PLATFORM_PI
#include "platform/PlatformTuning.h"
#endif
#if PLATFORM_DSI
int dsiActiveTerrainBuilds();
#endif
#if PLATFORM_PI
namespace
{
bool s_piTerrainStagingSlots[PLATFORM_MESH_STAGING_SLOTS] = {};
}
#endif

int renderTerrainStagingAcquire()
{
#if PLATFORM_PS2
    return ps2_mesh_staging_acquire();
#elif PLATFORM_PI
    for (int slot = 0; slot < PLATFORM_MESH_STAGING_SLOTS; ++slot)
    {
        if (!s_piTerrainStagingSlots[slot])
        {
            s_piTerrainStagingSlots[slot] = true;
            return slot;
        }
    }
    return RENDER_TERRAIN_STAGING_INVALID_SLOT;
#else
    return RENDER_TERRAIN_STAGING_INVALID_SLOT;
#endif
}

void renderTerrainStagingRelease(int slot)
{
#if PLATFORM_PS2
    ps2_mesh_staging_release(slot);
#elif PLATFORM_PI
    if (slot >= 0 && slot < PLATFORM_MESH_STAGING_SLOTS)
        s_piTerrainStagingSlots[slot] = false;
#else
    (void)slot;
#endif
}

std::vector<int_t>* renderTerrainStagingBuffers(int slot)
{
#if PLATFORM_PS2
    return ps2_mesh_staging_buffers(slot);
#else
    (void)slot;
    return nullptr;
#endif
}

int renderTerrainStagingSlotsInUse()
{
#if PLATFORM_PS2
    return ps2_mesh_staging_slots_in_use();
#elif PLATFORM_DSI
    // No pool to lease from, but a count all the same: see
    // dsiActiveTerrainBuilds() in WorldRendererDsi.cpp.
    return dsiActiveTerrainBuilds();
#elif PLATFORM_PI
    int count = 0;
    for (bool used : s_piTerrainStagingSlots) if (used) ++count;
    return count;
#else
    return 0;
#endif
}

bool renderTerrainStagingHasFreeSlot()
{
#if PLATFORM_PS2
    return ps2_mesh_staging_has_free_slot();
#elif PLATFORM_DSI
    return dsiActiveTerrainBuilds() < PLATFORM_MESH_STAGING_SLOTS;
#elif PLATFORM_PI
    return renderTerrainStagingSlotsInUse() < PLATFORM_MESH_STAGING_SLOTS;
#else
    return true;
#endif
}

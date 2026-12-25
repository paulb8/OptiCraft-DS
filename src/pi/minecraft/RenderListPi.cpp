// GLES2 has no display lists. Keep section/pass references and replay their
// immutable VBO meshes in one coarse origin-to-viewer matrix scope.
#include "net/minecraft/src/RenderList.h"

#if PLATFORM_PI

#include "net/minecraft/src/WorldRenderer.h"
#include "platform/RenderAPI.h"

RenderList::RenderList()
{
    originX = originY = originZ = 0;
    viewerX = viewerY = viewerZ = 0.0;
    initialized = false;
}

void RenderList::setup(int i, int j, int k, double d, double d1, double d2)
{
    initialized = true;
    terrainEntries.clear();
    originX = i;
    originY = j;
    originZ = k;
    viewerX = d;
    viewerY = d1;
    viewerZ = d2;
}

bool RenderList::matchesPos(int i, int j, int k)
{
    return initialized && i == originX && j == originY && k == originZ;
}

void RenderList::addTerrainRenderer(WorldRenderer* renderer, int_t pass)
{
    if (renderer != nullptr && pass >= 0 && pass <= 1)
        terrainEntries.push_back({renderer, pass});
}

void RenderList::render()
{
    if (!initialized || terrainEntries.empty())
        return;

    renderPushMatrix();
    renderTranslate(static_cast<float>(static_cast<double>(originX) - viewerX),
        static_cast<float>(static_cast<double>(originY) - viewerY),
        static_cast<float>(static_cast<double>(originZ) - viewerZ));

    for (const TerrainRenderEntry& entry : terrainEntries)
        if (entry.renderer != nullptr)
            entry.renderer->drawCapturedTerrain(entry.pass);

    // Connected-texture meshes bind their own atlas and must follow the base
    // terrain batch so the next section begins with /terrain.png restored.
    for (const TerrainRenderEntry& entry : terrainEntries)
        if (entry.renderer != nullptr)
            entry.renderer->renderExtraTerrainMeshes(entry.pass);

    renderPopMatrix();
}

void RenderList::reset()
{
    initialized = false;
    terrainEntries.clear();
}

#endif // PLATFORM_PI

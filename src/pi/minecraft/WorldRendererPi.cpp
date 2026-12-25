// Raspberry Pi terrain path. GLES2 has no display lists, so each section
// is built cooperatively and published as immutable VBO-backed meshes.
#include "platform/PlatformConfig.h"

#if PLATFORM_PI

#include "net/minecraft/src/WorldRenderer.h"
#include "java/Arithmetic.h"
#include "net/minecraft/src/Block.h"
#include "net/minecraft/src/Chunk.h"
#include "net/minecraft/src/ChunkCache.h"
#include "net/minecraft/src/ConnectedTextures.h"
#include "net/minecraft/src/RenderBlocks.h"
#include "net/minecraft/src/Tessellator.h"
#include "net/minecraft/src/TileEntity.h"
#include "net/minecraft/src/TileEntityRenderer.h"
#include "net/minecraft/src/World.h"
#include "platform/PlatformCompat.h"
#include "platform/PlatformTuning.h"
#include "platform/RenderAPI.h"

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace
{
bool piStepTimeExpired(std::uint64_t start)
{
    if (PLATFORM_CHUNK_BUILD_STEP_US <= 0) return false;
    const std::uint64_t now = PlatformCompat::getMonotonicMicros();
    return now > start && now - start >= static_cast<std::uint64_t>(PLATFORM_CHUNK_BUILD_STEP_US);
}
}

void WorldRenderer::updateRenderer()
{
    piStepDidWork = false;
    if (!needsUpdate)
    {
        if (piBuildActive) piResetBuildState();
        return;
    }
    (void)piBuildRendererStep(PLATFORM_CHUNK_BUILD_BLOCKS_PER_STEP);
}

void WorldRenderer::piResetBuildState()
{
    piBuildActive = false;
    piBuildSourceAvailability = 0u;
    piBuildSourceAvailabilityValid = false;
    piBuildPass = 0;
    piBuildCursor = 0;
    piBuildHasPass1 = false;
    piBuildChunkLit = false;
    piBuildDirtyDuringBuild = false;
    piStepDidWork = false;
    piBuildTileEntityRenderers.clear();
    for (int_t pass = 0; pass < 2; ++pass)
    {
        std::vector<int_t>().swap(piBuildRawBuffer[pass]);
        piBuildVertexCount[pass] = 0;
        piBuildHasTexture[pass] = false;
        piBuildHasColor[pass] = false;
        piBuildHasBrightness[pass] = false;
        piBuildDrew[pass] = false;
        piBuildExtraTextureMeshes[pass].clear();
    }
}

bool WorldRenderer::isTerrainBuildInProgress() const { return piBuildActive; }
bool WorldRenderer::lastTerrainBuildStepDidWork() const { return piStepDidWork; }

bool WorldRenderer::piBuildRendererStep(int_t blockBudget)
{
    piStepDidWork = false;
    if (worldObj == nullptr)
    {
        piResetBuildState();
        needsUpdate = false;
        return true;
    }

    const int_t x0 = posX, y0 = posY, z0 = posZ;
    const int_t x1 = posX + sizeWidth, y1 = posY + sizeHeight, z1 = posZ + sizeDepth;
    const int_t ccx0 = JavaArithmetic::intShr(x0 - 1, 4);
    const int_t ccx1 = JavaArithmetic::intShr(x1 + 1, 4);
    const int_t ccz0 = JavaArithmetic::intShr(z0 - 1, 4);
    const int_t ccz1 = JavaArithmetic::intShr(z1 + 1, 4);

    unsigned int sourceAvailability = 0u;
    unsigned int sourceBit = 1u;
    for (int_t ccx = ccx0; ccx <= ccx1; ++ccx)
        for (int_t ccz = ccz0; ccz <= ccz1; ++ccz, sourceBit <<= 1)
            if (worldObj->chunkExists(ccx, ccz)) sourceAvailability |= sourceBit;

    if (piBuildActive && piBuildSourceAvailabilityValid &&
        piBuildSourceAvailability != sourceAvailability)
    {
        piResetBuildState();
        return false;
    }

    int_t requested = 0;
    sourceBit = 1u;
    for (int_t ccx = ccx0; ccx <= ccx1; ++ccx)
    {
        for (int_t ccz = ccz0; ccz <= ccz1; ++ccz, sourceBit <<= 1)
        {
            if ((sourceAvailability & sourceBit) != 0u ||
                !worldObj->isChunkInLoadRadius(ccx, ccz))
                continue;
            worldObj->getChunkFromChunkCoords(ccx, ccz);
            ++requested;
            piStepDidWork = true;
            if (requested >= 1) return false;
        }
    }
    if (requested > 0) return false;

    const int_t totalBlocks = sizeWidth * sizeHeight * sizeDepth;
    if (blockBudget <= 0) blockBudget = totalBlocks;
    if (!piBuildActive)
    {
        piResetBuildState();
        for (int_t pass = 0; pass < 2; ++pass)
        {
            if (piLiveMesh[pass].persistentHandle == 0) renderStaticMeshCreate(piLiveMesh[pass]);
            if (piStagingMesh[pass].persistentHandle == 0) renderStaticMeshCreate(piStagingMesh[pass]);
            renderStaticMeshDestroy(piStagingMesh[pass]);
            renderStaticMeshCreate(piStagingMesh[pass]);
        }
        piBuildActive = true;
        piBuildSourceAvailability = sourceAvailability;
        piBuildSourceAvailabilityValid = true;
        piStepDidWork = true;
    }

    const std::uint64_t stepStart = PlatformCompat::getMonotonicMicros();
    int_t processed = 0;
    while (piBuildPass < 2)
    {
        if (piBuildPass == 1 && !piBuildHasPass1)
        {
            piBuildPass = 2;
            break;
        }

        ChunkCache cache(worldObj, x0 - 1, y0 - 1, z0 - 1, x1 + 1, y1 + 1, z1 + 1);
        RenderBlocks renderblocks(&cache);
        Tessellator *tessellator = &Tessellator::instance;
        tessellator->startDrawingQuads();
        tessellator->setTranslationD(-static_cast<double>(posX),
            -static_cast<double>(posY), -static_cast<double>(posZ));

        bool stepDrew = false;
        while (piBuildCursor < totalBlocks && processed < blockBudget)
        {
            if (processed > 0 && (processed & 15) == 0 && piStepTimeExpired(stepStart))
                break;

            const int_t cursor = piBuildCursor++;
            const int_t lx = cursor % sizeWidth;
            const int_t yz = cursor / sizeWidth;
            const int_t lz = yz % sizeDepth;
            const int_t ly = yz / sizeDepth;
            const int_t x = x0 + lx, y = y0 + ly, z = z0 + lz;
            ++processed;

            const int_t id = cache.getBlockId(x, y, z);
            if (id <= 0 || id >= Block::BLOCK_REGISTRY_SIZE) continue;
            Block *block = Block::blocksList[id];
            if (block == nullptr) continue;

            if (piBuildPass == 0 && Block::isBlockContainer[id])
            {
                TileEntity *te = cache.getBlockTileEntity(x, y, z);
                if (te != nullptr && TileEntityRenderer::instance.hasSpecialRenderer(te) &&
                    std::find(piBuildTileEntityRenderers.begin(), piBuildTileEntityRenderers.end(), te) ==
                        piBuildTileEntityRenderers.end())
                    piBuildTileEntityRenderers.push_back(te);
            }

            const int_t blockPass = block->getRenderBlockPass();
            if (piBuildPass == 0 && blockPass != 0) piBuildHasPass1 = true;
            if (blockPass != piBuildPass) continue;
            stepDrew |= renderblocks.renderBlockByRenderType(block, x, y, z);
        }

        tessellator->captureTextureGroups(piBuildExtraTextureMeshes[piBuildPass], true);
        RenderCapturedMesh stepMesh;
        if (tessellator->capture(stepMesh) && !stepMesh.empty())
        {
            if (piBuildVertexCount[piBuildPass] == 0)
            {
                piBuildHasTexture[piBuildPass] = stepMesh.hasTexture;
                piBuildHasColor[piBuildPass] = stepMesh.hasColor;
                piBuildHasBrightness[piBuildPass] = stepMesh.hasBrightness;
            }
            else if (stepMesh.stride != 32)
            {
                piResetBuildState();
                return false;
            }
            piBuildRawBuffer[piBuildPass].insert(piBuildRawBuffer[piBuildPass].end(),
                stepMesh.raw.begin(), stepMesh.raw.end());
            piBuildVertexCount[piBuildPass] += stepMesh.vertexCount;
            piBuildDrew[piBuildPass] = true;
        }
        piBuildDrew[piBuildPass] |= stepDrew;
        piBuildChunkLit |= Chunk::isLit;
        tessellator->setTranslationD(0.0, 0.0, 0.0);
        piStepDidWork |= processed > 0;

        if (piBuildCursor < totalBlocks) return false;

        if (piBuildVertexCount[piBuildPass] > 0 && !piBuildRawBuffer[piBuildPass].empty())
        {
            RenderInterleavedMesh mesh;
            mesh.data = piBuildRawBuffer[piBuildPass].data();
            mesh.stride = 32;
            mesh.count = piBuildVertexCount[piBuildPass];
            mesh.primitive = Tessellator::convertQuadsToTriangles
                ? RenderPrimitive::Triangles : RenderPrimitive::Quads;
            mesh.hasTexture = piBuildHasTexture[piBuildPass];
            mesh.texCoordOffset = 12;
            mesh.hasColor = piBuildHasColor[piBuildPass];
            mesh.colorOffset = 20;
            mesh.hasBrightness = piBuildHasBrightness[piBuildPass];
            mesh.brightnessOffset = 28;
            if (!renderStaticMeshCompile(piStagingMesh[piBuildPass], mesh))
            {
                piResetBuildState();
                needsUpdate = true;
                return false;
            }
        }

        std::vector<int_t>().swap(piBuildRawBuffer[piBuildPass]);
        ++piBuildPass;
        piBuildCursor = 0;
        if (processed >= blockBudget) return false;
        if (piStepTimeExpired(stepStart)) return false;
    }

    for (TileEntity *te : piBuildTileEntityRenderers)
    {
        if (std::find(tileEntityRenderers.begin(), tileEntityRenderers.end(), te) == tileEntityRenderers.end())
            pushUniqueTileEntityRef(tileEntities, te);
    }
    for (TileEntity *te : tileEntityRenderers)
    {
        if (std::find(piBuildTileEntityRenderers.begin(), piBuildTileEntityRenderers.end(), te) ==
            piBuildTileEntityRenderers.end())
            eraseAllTileEntityRefs(tileEntities, te);
    }

    for (int_t pass = 0; pass < 2; ++pass)
    {
        std::swap(piLiveMesh[pass], piStagingMesh[pass]);
        piExtraTextureMeshes[pass].swap(piBuildExtraTextureMeshes[pass]);
        _skipRenderPass[pass] = !(piBuildDrew[pass] || !piExtraTextureMeshes[pass].empty());
    }
    tileEntityRenderers = piBuildTileEntityRenderers;
    isChunkLit = piBuildChunkLit;
    isInitialized = true;
    const bool dirtyDuringBuild = piBuildDirtyDuringBuild;
    needsUpdate = dirtyDuringBuild;
    ++chunksUpdated;
    piResetBuildState();
    piStepDidWork = true;
    return true;
}

bool WorldRenderer::drawCapturedTerrain(int_t pass)
{
    if (pass < 0 || pass > 1 || !isInFrustum || !isInitialized || _skipRenderPass[pass])
        return false;
    renderPushMatrix();
    renderTranslate(static_cast<float>(posXClip), static_cast<float>(posYClip), static_cast<float>(posZClip));
    const bool drew = renderStaticMeshDraw(piLiveMesh[pass]);
    renderPopMatrix();
    return drew;
}

void WorldRenderer::renderExtraTerrainMeshes(int_t pass)
{
    if (pass < 0 || pass > 1 || _skipRenderPass[pass] || piExtraTextureMeshes[pass].empty())
        return;
    renderPushMatrix();
    renderTranslate(static_cast<float>(posXClip), static_cast<float>(posYClip), static_cast<float>(posZClip));
    for (const TessellatorTextureMesh& group : piExtraTextureMeshes[pass])
    {
        renderBindTexture(group.textureId);
        (void)renderDrawCaptured(group.mesh);
    }
    renderPopMatrix();
    renderBindTexture(ConnectedTextures::getTerrainTextureId());
}

#endif // PLATFORM_PI

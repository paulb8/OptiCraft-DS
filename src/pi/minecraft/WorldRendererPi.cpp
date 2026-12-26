// Raspberry Pi 1 terrain builder. GLES2 has no display lists, so this uses
// the shared RenderStaticMesh capture/publish path and bounded incremental
// tessellator batches. Only the main thread touches the GL-backed mesh objects.
#include "platform/PlatformConfig.h"
#include "platform/Log.h"

#if PLATFORM_PI

#include "platform/StaticLocal.h"
#include "net/minecraft/src/WorldRenderer.h"
#include "java/Arithmetic.h"
#include "platform/RenderAPI.h"
#include "platform/RenderTerrainStaging.h"
#include "platform/PlatformTuning.h"
#include "platform/PlatformCompat.h"
#include "net/minecraft/src/World.h"
#include "net/minecraft/src/ConnectedTextures.h"
#include "net/minecraft/src/Block.h"
#include "net/minecraft/src/RenderBlocks.h"
#include "net/minecraft/src/Tessellator.h"
#include "net/minecraft/src/Chunk.h"
#include "net/minecraft/src/ChunkCache.h"
#include "net/minecraft/src/TileEntity.h"
#include "net/minecraft/src/TileEntityRenderer.h"

#include <algorithm>
#include <cstdint>
#include <utility>

namespace
{
constexpr std::size_t kPiTerrainRawPassBytes = 320u * 1024u;
constexpr std::size_t kPiExtraTexturePassBytes = 128u * 1024u;
}

void WorldRenderer::updateRenderer()
{
    piStepDidWork = false;
    if (piBuildRetryCooldown > 0)
    {
        --piBuildRetryCooldown;
        return;
    }
    if (needsUpdate)
        piBuildRendererStep(PLATFORM_CHUNK_BUILD_BLOCKS_PER_STEP);
}

void WorldRenderer::piResetBuildState(bool recreateStaging)
{
    if (piBuildStagingSlot != RENDER_TERRAIN_STAGING_INVALID_SLOT)
    {
        renderTerrainStagingRelease(piBuildStagingSlot);
        piBuildStagingSlot = RENDER_TERRAIN_STAGING_INVALID_SLOT;
    }
    piBuildActive = false;
    piBuildSourceAvailability = 0u;
    piBuildSourceAvailabilityValid = false;
    piBuildPass = 0;
    piBuildCursor = 0;
    piBuildHasPass1 = false;
    piBuildChunkLit = false;
    piBuildDirtyDuringBuild = false;
    piBuildTruncated = false;
    piStepDidWork = false;
    piBuildTileEntityRenderers.clear();
    for (int_t pass = 0; pass < 2; ++pass)
    {
        std::vector<int_t>().swap(piBuildRawBuffer[pass]);
        piBuildExtraTextureMeshes[pass].clear();
        piBuildVertexCount[pass] = 0;
        piBuildHasTexture[pass] = false;
        piBuildHasColor[pass] = false;
        piBuildHasNormals[pass] = false;
        piBuildHasBrightness[pass] = false;
        renderStaticMeshDestroy(piStagingMesh[pass]);
        if (recreateStaging)
            renderStaticMeshCreate(piStagingMesh[pass]);
    }
}

bool WorldRenderer::isTerrainBuildInProgress() const
{
    return piBuildActive;
}

bool WorldRenderer::lastTerrainBuildStepDidWork() const
{
    return piStepDidWork;
}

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
    {
        for (int_t ccz = ccz0; ccz <= ccz1; ++ccz, sourceBit <<= 1)
        {
            if (worldObj->chunkExists(ccx, ccz))
                sourceAvailability |= sourceBit;
        }
    }

    if (piBuildActive && piBuildSourceAvailabilityValid &&
        piBuildSourceAvailability != sourceAvailability)
    {
        piResetBuildState();
        return false;
    }

    int_t requestedDependencies = 0;
    sourceBit = 1u;
    for (int_t ccx = ccx0; ccx <= ccx1; ++ccx)
    {
        for (int_t ccz = ccz0; ccz <= ccz1; ++ccz, sourceBit <<= 1)
        {
            if ((sourceAvailability & sourceBit) != 0u ||
                !worldObj->isChunkInLoadRadius(ccx, ccz))
                continue;
            worldObj->getChunkFromChunkCoords(ccx, ccz);
            ++requestedDependencies;
            piStepDidWork = true;
            if (requestedDependencies >= 1)
                return false;
        }
    }
    if (requestedDependencies > 0)
        return false;

    if (!piBuildActive)
    {
        piResetBuildState();
        piBuildStagingSlot = renderTerrainStagingAcquire();
        if (piBuildStagingSlot == RENDER_TERRAIN_STAGING_INVALID_SLOT)
            return false;
        for (int_t pass = 0; pass < 2; ++pass)
            if (piStagingMesh[pass].persistentHandle == 0)
                renderStaticMeshCreate(piStagingMesh[pass]);
        piBuildActive = true;
        piBuildSourceAvailability = sourceAvailability;
        piBuildSourceAvailabilityValid = true;
    }

    const int_t totalBlocks = sizeWidth * sizeHeight * sizeDepth;
    if (blockBudget <= 0)
        blockBudget = totalBlocks;

    const std::uint64_t stepStartUs = PlatformCompat::getMonotonicMicros();
    int_t processed = 0;

    while (piBuildPass < 2)
    {
        if (piBuildPass == 1 && !piBuildHasPass1)
        {
            piBuildPass = 2;
            break;
        }

        Chunk::isLit = false;
        StaticLocal<ChunkCache, ChunkCache> cacheHolder(worldObj,
            x0 - 1, y0 - 1, z0 - 1, x1 + 1, y1 + 1, z1 + 1);
        ChunkCache &cache = cacheHolder.get();
        RenderBlocks renderBlocks(&cache);
        Tessellator *tessellator = &Tessellator::instance;
        tessellator->startDrawingQuads();
        tessellator->setTranslationD(-static_cast<double>(posX),
            -static_cast<double>(posY), -static_cast<double>(posZ));

        while (piBuildCursor < totalBlocks && processed < blockBudget)
        {
            if (processed > 0 && (processed & 15) == 0 &&
                PLATFORM_CHUNK_BUILD_STEP_US > 0)
            {
                const std::uint64_t now = PlatformCompat::getMonotonicMicros();
                if (now > stepStartUs &&
                    now - stepStartUs >= static_cast<std::uint64_t>(PLATFORM_CHUNK_BUILD_STEP_US))
                    break;
            }

            const int_t cursor = piBuildCursor++;
            // WorldRenderer sections are constructed with a 16-block size.
            // Use shifts and masks instead of integer division/modulo: ARM1176
            // has no hardware integer divide, so the generic arithmetic would
            // otherwise call software helpers for every visited block.
            const int_t lx = cursor & 15;
            const int_t yz = cursor >> 4;
            const int_t lz = yz & 15;
            const int_t ly = yz >> 4;
            const int_t x = x0 + lx, y = y0 + ly, z = z0 + lz;
            ++processed;

            const int_t id = cache.getBlockId(x, y, z);
            if (id <= 0 || id >= Block::BLOCK_REGISTRY_SIZE)
                continue;
            Block *block = Block::blocksList[id];
            if (block == nullptr)
                continue;

            if (piBuildPass == 0 && Block::isBlockContainer[id])
            {
                TileEntity *te = cache.getBlockTileEntity(x, y, z);
                if (te != nullptr && TileEntityRenderer::instance.hasSpecialRenderer(te) &&
                    std::find(piBuildTileEntityRenderers.begin(),
                        piBuildTileEntityRenderers.end(), te) == piBuildTileEntityRenderers.end())
                    piBuildTileEntityRenderers.push_back(te);
            }

            const int_t blockPass = block->getRenderBlockPass();
            if (piBuildPass == 0 && blockPass != 0)
                piBuildHasPass1 = true;
            if (blockPass != piBuildPass)
                continue;

            (void)renderBlocks.renderBlockByRenderType(block, x, y, z);
        }

        tessellator->captureTextureGroups(piBuildExtraTextureMeshes[piBuildPass], true);

        // Keep per-section CPU staging bounded for the Pi 1's 256 MB system.
        // Only append whole primitive groups so a truncated pass remains valid.
        std::size_t extraBytes = 0;
        auto &extraGroups = piBuildExtraTextureMeshes[piBuildPass];
        for (auto it = extraGroups.begin(); it != extraGroups.end();)
        {
            const std::size_t bytes = it->mesh.byteSize();
            if (bytes > kPiExtraTexturePassBytes - extraBytes)
            {
                piBuildTruncated = true;
                it = extraGroups.erase(it);
            }
            else
            {
                extraBytes += bytes;
                ++it;
            }
        }

        RenderCapturedMesh stepMesh;
        if (tessellator->capture(stepMesh))
        {
            const std::size_t currentBytes =
                piBuildRawBuffer[piBuildPass].size() * sizeof(int_t);
            const std::size_t availableBytes = currentBytes < kPiTerrainRawPassBytes
                ? kPiTerrainRawPassBytes - currentBytes : 0u;
            std::size_t keepVertices = std::min<std::size_t>(
                static_cast<std::size_t>(stepMesh.vertexCount),
                availableBytes / static_cast<std::size_t>(stepMesh.stride));
            if (stepMesh.primitive == RenderPrimitive::Quads)
                keepVertices -= keepVertices % 4u;
            else if (stepMesh.primitive == RenderPrimitive::Triangles)
                keepVertices -= keepVertices % 3u;
            if (keepVertices < static_cast<std::size_t>(stepMesh.vertexCount))
                piBuildTruncated = true;

            const std::size_t keepWords =
                keepVertices * static_cast<std::size_t>(stepMesh.stride) / sizeof(int_t);
            piBuildRawBuffer[piBuildPass].insert(piBuildRawBuffer[piBuildPass].end(),
                stepMesh.raw.begin(), stepMesh.raw.begin() + keepWords);
            piBuildVertexCount[piBuildPass] += static_cast<int_t>(keepVertices);
            piBuildHasTexture[piBuildPass] |= stepMesh.hasTexture;
            piBuildHasColor[piBuildPass] |= stepMesh.hasColor;
            piBuildHasNormals[piBuildPass] |= stepMesh.hasNormals;
            piBuildHasBrightness[piBuildPass] |= stepMesh.hasBrightness;
        }
        piBuildChunkLit |= Chunk::isLit;
        tessellator->setTranslationD(0.0, 0.0, 0.0);
        piStepDidWork |= processed > 0;

        if (piBuildCursor < totalBlocks)
            return false;

        if (piBuildVertexCount[piBuildPass] > 0 &&
            !piBuildRawBuffer[piBuildPass].empty())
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
            mesh.hasNormals = piBuildHasNormals[piBuildPass];
            mesh.normalOffset = 24;
            mesh.hasBrightness = piBuildHasBrightness[piBuildPass];
            mesh.brightnessOffset = 28;
            if (!renderStaticMeshCompile(piStagingMesh[piBuildPass], mesh, false))
            {
                piResetBuildState();
                piBuildRetryCooldown = 60;
                needsUpdate = true;
                return false;
            }
        }
        ++piBuildPass;
        piBuildCursor = 0;
        if (processed >= blockBudget)
            return false;
    }

    for (TileEntity *te : piBuildTileEntityRenderers)
    {
        if (std::find(tileEntityRenderers.begin(), tileEntityRenderers.end(), te) ==
            tileEntityRenderers.end())
            pushUniqueTileEntityRef(tileEntities, te);
    }
    for (TileEntity *te : tileEntityRenderers)
    {
        if (std::find(piBuildTileEntityRenderers.begin(),
            piBuildTileEntityRenderers.end(), te) == piBuildTileEntityRenderers.end())
            eraseAllTileEntityRefs(tileEntities, te);
    }

    for (int_t pass = 0; pass < 2; ++pass)
    {
        std::swap(piLiveMesh[pass], piStagingMesh[pass]);
        piExtraTextureMeshes[pass].swap(piBuildExtraTextureMeshes[pass]);
        _skipRenderPass[pass] = !(piBuildVertexCount[pass] > 0 ||
            !piExtraTextureMeshes[pass].empty());
    }
    tileEntityRenderers = piBuildTileEntityRenderers;
    isChunkLit = piBuildChunkLit;
    isInitialized = true;
    needsUpdate = piBuildDirtyDuringBuild;
#if MC_LOG_LEVEL > 0
    if (piBuildTruncated)
        MC_LOG_INFO("pi-terrain", "section %d,%d,%d hit its bounded mesh staging cap",
            static_cast<int>(posX), static_cast<int>(posY), static_cast<int>(posZ));
#endif
    ++chunksUpdated;
    piResetBuildState();
    piStepDidWork = true;
    return true;
}

void WorldRenderer::renderExtraTerrainMeshes(int_t pass)
{
    if (pass < 0 || pass > 1 || _skipRenderPass[pass] ||
        piExtraTextureMeshes[pass].empty())
        return;

    // Texture-group meshes are base-atlas alternatives. Bind them on unit 0
    // explicitly: the lightmap path may have left unit 1 active after terrain.
    constexpr int kTextureUnit0 = 0x84C0; // GL_TEXTURE0
    renderSetActiveTextureUnit(kTextureUnit0);
    renderPushMatrix();
    renderTranslate(static_cast<float>(posXClip),
        static_cast<float>(posYClip), static_cast<float>(posZClip));
    for (const TessellatorTextureMesh &group : piExtraTextureMeshes[pass])
    {
        renderSetActiveTextureUnit(kTextureUnit0);
        renderBindTexture(group.textureId);
        (void)renderDrawCaptured(group.mesh);
    }
    renderPopMatrix();
    renderSetActiveTextureUnit(kTextureUnit0);
    renderBindTexture(ConnectedTextures::getTerrainTextureId());
}

bool WorldRenderer::drawCapturedTerrain(int_t pass)
{
    if (pass < 0 || pass > 1 || !isInFrustum ||
        !isInitialized || _skipRenderPass[pass])
        return false;

    constexpr int kTextureUnit0 = 0x84C0; // GL_TEXTURE0
    renderSetActiveTextureUnit(kTextureUnit0);
    renderBindTexture(ConnectedTextures::getTerrainTextureId());
    renderPushMatrix();
    renderTranslate(static_cast<float>(posXClip),
        static_cast<float>(posYClip), static_cast<float>(posZClip));
    const bool drew = renderStaticMeshDraw(piLiveMesh[pass]);
    renderPopMatrix();
    return drew;
}

#endif // PLATFORM_PI

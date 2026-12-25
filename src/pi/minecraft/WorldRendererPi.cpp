// Raspberry Pi terrain path. GLES2 has no display lists, so each section
// is captured once into an immutable VBO and replayed with the live matrices.
#include "platform/PlatformConfig.h"

#if PLATFORM_PI

#include "net/minecraft/src/WorldRenderer.h"

#include <algorithm>
#include <vector>

#include "java/Arithmetic.h"
#include "net/minecraft/src/Block.h"
#include "net/minecraft/src/Chunk.h"
#include "net/minecraft/src/ChunkCache.h"
#include "net/minecraft/src/ConnectedTextures.h"
#include "net/minecraft/src/RenderBlocks.h"
#include "net/minecraft/src/TileEntity.h"
#include "net/minecraft/src/TileEntityRenderer.h"
#include "net/minecraft/src/World.h"
#include "platform/RenderAPI.h"

namespace
{
RenderInterleavedMesh makeInterleavedView(const RenderCapturedMesh& captured)
{
    RenderInterleavedMesh view;
    view.data = captured.raw.data();
    view.stride = captured.stride;
    view.count = captured.vertexCount;
    view.primitive = captured.primitive;
    view.positionShort = captured.positionShort;
    view.hasTexture = captured.hasTexture;
    view.texCoordOffset = captured.texCoordOffset;
    view.hasColor = captured.hasColor;
    view.colorOffset = captured.colorOffset;
    view.hasNormals = captured.hasNormals;
    view.normalOffset = captured.normalOffset;
    view.hasBrightness = captured.hasBrightness;
    view.brightnessOffset = captured.brightnessOffset;
    return view;
}
}

void WorldRenderer::updateRenderer()
{
    if (!needsUpdate || worldObj == nullptr)
        return;

    const int_t x0 = posX;
    const int_t y0 = posY;
    const int_t z0 = posZ;
    const int_t x1 = posX + sizeWidth;
    const int_t y1 = posY + sizeHeight;
    const int_t z1 = posZ + sizeDepth;

    // Match vanilla's renderer dependency contract: never publish a section
    // built against air where a neighbouring column is still expected.
    const int_t ccx0 = JavaArithmetic::intShr(x0 - 1, 4);
    const int_t ccx1 = JavaArithmetic::intShr(x1 + 1, 4);
    const int_t ccz0 = JavaArithmetic::intShr(z0 - 1, 4);
    const int_t ccz1 = JavaArithmetic::intShr(z1 + 1, 4);
    for (int_t ccx = ccx0; ccx <= ccx1; ++ccx)
    {
        for (int_t ccz = ccz0; ccz <= ccz1; ++ccz)
        {
            if (!worldObj->chunkExists(ccx, ccz))
                worldObj->getChunkFromChunkCoords(ccx, ccz);
            if (!worldObj->chunkExists(ccx, ccz))
                return;
        }
    }

    std::vector<TessellatorTextureMesh> stagedExtraTextureMeshes[2];
    std::vector<TileEntity*> rebuiltTileEntityRenderers;
    Chunk::isLit = false;

    const int_t margin = 1;
    ChunkCache chunkcache(worldObj, x0 - margin, y0 - margin, z0 - margin,
        x1 + margin, y1 + margin, z1 + margin);
    RenderBlocks renderblocks(&chunkcache);
    Tessellator* tessellator = &Tessellator::instance;

    for (int_t pass = 0; pass < 2; ++pass)
    {
        renderStaticMeshDestroy(piStagingMesh[pass]);
        renderStaticMeshCreate(piStagingMesh[pass]);
        _skipRenderPass[pass] = true;
    }

    for (int_t pass = 0; pass < 2; )
    {
        bool hasOtherPass = false;
        bool drewAnything = false;
        tessellator->startDrawingQuads();
        tessellator->setTranslationD(-static_cast<double>(posX),
            -static_cast<double>(posY), -static_cast<double>(posZ));

        for (int_t y = y0; y < y1; ++y)
        {
            for (int_t z = z0; z < z1; ++z)
            {
                for (int_t x = x0; x < x1; ++x)
                {
                    const int_t id = chunkcache.getBlockId(x, y, z);
                    if (id <= 0 || id >= Block::BLOCK_REGISTRY_SIZE)
                        continue;

                    Block* block = Block::blocksList[id];
                    if (block == nullptr)
                        continue;

                    if (pass == 0 && Block::isBlockContainer[id])
                    {
                        TileEntity* te = chunkcache.getBlockTileEntity(x, y, z);
                        if (te != nullptr && TileEntityRenderer::instance.hasSpecialRenderer(te) &&
                            std::find(rebuiltTileEntityRenderers.begin(), rebuiltTileEntityRenderers.end(), te) ==
                                rebuiltTileEntityRenderers.end())
                            rebuiltTileEntityRenderers.push_back(te);
                    }

                    if (block->getRenderBlockPass() != pass)
                    {
                        hasOtherPass = true;
                        continue;
                    }

                    drewAnything |= renderblocks.renderBlockByRenderType(block, x, y, z);
                }
            }
        }

        tessellator->captureTextureGroups(stagedExtraTextureMeshes[pass]);
        RenderCapturedMesh captured;
        if (tessellator->capture(captured) && !captured.empty())
        {
            const RenderInterleavedMesh view = makeInterleavedView(captured);
            (void)renderStaticMeshCompile(piStagingMesh[pass], view);
        }
        else
        {
            renderStaticMeshDestroy(piStagingMesh[pass]);
        }
        tessellator->setTranslationD(0.0, 0.0, 0.0);

        _skipRenderPass[pass] = !(drewAnything || !stagedExtraTextureMeshes[pass].empty());
        if (!hasOtherPass)
            break;
        ++pass;
    }

    // Update the global tile-entity render list only after both terrain passes
    // are ready, then publish both meshes together.
    for (TileEntity* te : rebuiltTileEntityRenderers)
    {
        if (std::find(tileEntityRenderers.begin(), tileEntityRenderers.end(), te) ==
            tileEntityRenderers.end())
            pushUniqueTileEntityRef(tileEntities, te);
    }
    for (TileEntity* te : tileEntityRenderers)
    {
        if (std::find(rebuiltTileEntityRenderers.begin(), rebuiltTileEntityRenderers.end(), te) ==
            rebuiltTileEntityRenderers.end())
            eraseAllTileEntityRefs(tileEntities, te);
    }

    for (int_t pass = 0; pass < 2; ++pass)
    {
        std::swap(piLiveMesh[pass], piStagingMesh[pass]);
        renderStaticMeshDestroy(piStagingMesh[pass]);
        piExtraTextureMeshes[pass].swap(stagedExtraTextureMeshes[pass]);
    }

    isChunkLit = Chunk::isLit;
    isInitialized = true;
    tileEntityRenderers.swap(rebuiltTileEntityRenderers);
    needsUpdate = false;
    ++chunksUpdated;
}

bool WorldRenderer::drawCapturedTerrain(int_t pass)
{
    if (pass < 0 || pass > 1 || !isInFrustum || !isInitialized || _skipRenderPass[pass])
        return false;

    renderPushMatrix();
    renderTranslate(static_cast<float>(posXClip), static_cast<float>(posYClip),
        static_cast<float>(posZClip));
    const bool drew = renderStaticMeshDraw(piLiveMesh[pass]);
    renderPopMatrix();
    return drew;
}

void WorldRenderer::renderExtraTerrainMeshes(int_t pass)
{
    if (pass < 0 || pass > 1 || _skipRenderPass[pass] || piExtraTextureMeshes[pass].empty())
        return;

    renderPushMatrix();
    renderTranslate(static_cast<float>(posXClip), static_cast<float>(posYClip),
        static_cast<float>(posZClip));
    for (const TessellatorTextureMesh& group : piExtraTextureMeshes[pass])
    {
        renderBindTexture(group.textureId);
        (void)renderDrawCaptured(group.mesh);
    }
    renderPopMatrix();
    renderBindTexture(ConnectedTextures::getTerrainTextureId());
}

#endif // PLATFORM_PI

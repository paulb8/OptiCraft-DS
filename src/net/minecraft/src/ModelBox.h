#pragma once

#include <string>

class ModelRenderer;
class PositionTextureVertex;
class Tessellator;
class TexturedQuad;

// net.minecraft.src.ModelBox
class ModelBox
{
public:
    ModelBox(ModelRenderer* renderer, int textureOffsetX, int textureOffsetY,
             float x, float y, float z, int sizeX, int sizeY, int sizeZ, float scale);
    ~ModelBox();

    void render(Tessellator* tessellator, float scale) const;
    void emitInto(Tessellator* tessellator, float scale) const;
    ModelBox* setBoxName(const std::string& name);
    TexturedQuad* getQuad(int index) const;

    const float posX1;
    const float posY1;
    const float posZ1;
    const float posX2;
    const float posY2;
    const float posZ2;
    std::string boxName;

private:
#if defined(DSI_PLATFORM)
    // 4 MB target: a box is kept as the handful of numbers it was built from
    // (~40 bytes) and its 6 quads are generated when it is emitted. The
    // desktop layout below costs ~2 KB and ~70 heap allocations per box; the
    // game builds several hundred boxes at startup, which was ~900 KB.
    // Emitting is not a per-frame cost: ModelRenderer captures the result
    // into a static mesh the first time a part is drawn.
    float x1, y1, z1, x2, y2, z2; // corners, scale and mirror already applied
    float textureWidth, textureHeight;
    short textureOffsetX, textureOffsetY;
    short sizeX, sizeY, sizeZ;
    bool mirror;
#else
    PositionTextureVertex* vertexPositions[8];
    TexturedQuad* quadList[6];
#endif
};

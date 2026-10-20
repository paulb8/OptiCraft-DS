#include "ModelBox.h"

#include "ModelRenderer.h"
#include "PositionTextureVertex.h"
#include "TexturedQuad.h"

#if defined(DSI_PLATFORM)

#include "Tessellator.h"

ModelBox::ModelBox(ModelRenderer* renderer, int textureOffsetXIn, int textureOffsetYIn,
                   float x, float y, float z, int sizeXIn, int sizeYIn, int sizeZIn, float scale) :
    posX1(x),
    posY1(y),
    posZ1(z),
    posX2(x + static_cast<float>(sizeXIn)),
    posY2(y + static_cast<float>(sizeYIn)),
    posZ2(z + static_cast<float>(sizeZIn)),
    boxName(),
    x1(x - scale),
    y1(y - scale),
    z1(z - scale),
    x2(x + static_cast<float>(sizeXIn) + scale),
    y2(y + static_cast<float>(sizeYIn) + scale),
    z2(z + static_cast<float>(sizeZIn) + scale),
    textureWidth(renderer != nullptr ? renderer->textureWidth : 64.0f),
    textureHeight(renderer != nullptr ? renderer->textureHeight : 32.0f),
    textureOffsetX(static_cast<short>(textureOffsetXIn)),
    textureOffsetY(static_cast<short>(textureOffsetYIn)),
    sizeX(static_cast<short>(sizeXIn)),
    sizeY(static_cast<short>(sizeYIn)),
    sizeZ(static_cast<short>(sizeZIn)),
    mirror(renderer != nullptr && renderer->mirror)
{
    if (mirror)
    {
        const float swap = x2;
        x2 = x1;
        x1 = swap;
    }
}

ModelBox::~ModelBox()
{
}

void ModelBox::emitInto(Tessellator* tessellator, float scale) const
{
    // Same 8 corners, 6 faces, texture rectangles and winding as the desktop
    // constructor further down; kept in the same order so the two can be
    // compared line for line.
    const float corner[8][3] = {
        {x1, y1, z1}, {x2, y1, z1}, {x2, y2, z1}, {x1, y2, z1},
        {x1, y1, z2}, {x2, y1, z2}, {x2, y2, z2}, {x1, y2, z2},
    };
    const int tx = textureOffsetX, ty = textureOffsetY;
    const struct Face
    {
        unsigned char v[4];
        int u1, v1, u2, v2;
    } faces[6] = {
        {{5, 1, 2, 6}, tx + sizeZ + sizeX, ty + sizeZ, tx + sizeZ + sizeX + sizeZ, ty + sizeZ + sizeY},
        {{0, 4, 7, 3}, tx, ty + sizeZ, tx + sizeZ, ty + sizeZ + sizeY},
        {{5, 4, 0, 1}, tx + sizeZ, ty, tx + sizeZ + sizeX, ty + sizeZ},
        {{2, 3, 7, 6}, tx + sizeZ + sizeX, ty + sizeZ, tx + sizeZ + sizeX + sizeX, ty},
        {{1, 0, 3, 2}, tx + sizeZ, ty + sizeZ, tx + sizeZ + sizeX, ty + sizeZ + sizeY},
        {{4, 5, 6, 7}, tx + sizeZ + sizeX + sizeZ, ty + sizeZ, tx + sizeZ + sizeX + sizeZ + sizeX, ty + sizeZ + sizeY},
    };

    for (const Face& face : faces)
    {
        // Texture corners in the order TexturedQuad assigns them: (u2,v1),
        // (u1,v1), (u1,v2), (u2,v2).
        const float us[4] = {face.u2 / textureWidth, face.u1 / textureWidth, face.u1 / textureWidth, face.u2 / textureWidth};
        const float vs[4] = {face.v1 / textureHeight, face.v1 / textureHeight, face.v2 / textureHeight, face.v2 / textureHeight};

        // A mirrored box reverses each face's vertex order (flipFace()).
        int order[4] = {0, 1, 2, 3};
        if (mirror)
        {
            order[0] = 3;
            order[1] = 2;
            order[2] = 1;
            order[3] = 0;
        }

        // Normal = normalize((p1 - p2) x (p1 - p0)), as TexturedQuad computes
        // it. The faces are axis-aligned, so exactly one component survives
        // and only its sign matters: no square root needed.
        const float* p0 = corner[face.v[order[0]]];
        const float* p1 = corner[face.v[order[1]]];
        const float* p2 = corner[face.v[order[2]]];
        const float a[3] = {p1[0] - p2[0], p1[1] - p2[1], p1[2] - p2[2]};
        const float b[3] = {p1[0] - p0[0], p1[1] - p0[1], p1[2] - p0[2]};
        const float n[3] = {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]};
        float unit[3] = {0.0f, 0.0f, 0.0f};
        int axis = 0;
        for (int k = 1; k < 3; ++k)
            if ((n[k] < 0 ? -n[k] : n[k]) > (n[axis] < 0 ? -n[axis] : n[axis]))
                axis = k;
        if (n[axis] != 0.0f)
            unit[axis] = n[axis] < 0.0f ? -1.0f : 1.0f;
        tessellator->setNormal(unit[0], unit[1], unit[2]);

        for (int i = 0; i < 4; ++i)
        {
            const float* p = corner[face.v[order[i]]];
            tessellator->addVertexWithUV(p[0] * scale, p[1] * scale, p[2] * scale, us[order[i]], vs[order[i]]);
        }
    }
}

void ModelBox::render(Tessellator* tessellator, float scale) const
{
    tessellator->startDrawingQuads();
    emitInto(tessellator, scale);
    tessellator->draw();
}

TexturedQuad* ModelBox::getQuad(int) const
{
    return nullptr; // No quad objects exist on this target.
}

#else

ModelBox::ModelBox(ModelRenderer* renderer, int textureOffsetX, int textureOffsetY,
                   float x, float y, float z, int sizeX, int sizeY, int sizeZ, float scale) :
    posX1(x),
    posY1(y),
    posZ1(z),
    posX2(x + static_cast<float>(sizeX)),
    posY2(y + static_cast<float>(sizeY)),
    posZ2(z + static_cast<float>(sizeZ)),
    boxName()
{
    for (int i = 0; i < 8; ++i)
        vertexPositions[i] = nullptr;
    for (int i = 0; i < 6; ++i)
        quadList[i] = nullptr;

    float x2 = x + static_cast<float>(sizeX);
    float y2 = y + static_cast<float>(sizeY);
    float z2 = z + static_cast<float>(sizeZ);
    x -= scale;
    y -= scale;
    z -= scale;
    x2 += scale;
    y2 += scale;
    z2 += scale;

    if (renderer != nullptr && renderer->mirror)
    {
        const float swap = x2;
        x2 = x;
        x = swap;
    }

    PositionTextureVertex* v0 = new PositionTextureVertex(x, y, z, 0.0f, 0.0f);
    PositionTextureVertex* v1 = new PositionTextureVertex(x2, y, z, 0.0f, 8.0f);
    PositionTextureVertex* v2 = new PositionTextureVertex(x2, y2, z, 8.0f, 8.0f);
    PositionTextureVertex* v3 = new PositionTextureVertex(x, y2, z, 8.0f, 0.0f);
    PositionTextureVertex* v4 = new PositionTextureVertex(x, y, z2, 0.0f, 0.0f);
    PositionTextureVertex* v5 = new PositionTextureVertex(x2, y, z2, 0.0f, 8.0f);
    PositionTextureVertex* v6 = new PositionTextureVertex(x2, y2, z2, 8.0f, 8.0f);
    PositionTextureVertex* v7 = new PositionTextureVertex(x, y2, z2, 8.0f, 0.0f);

    vertexPositions[0] = v0;
    vertexPositions[1] = v1;
    vertexPositions[2] = v2;
    vertexPositions[3] = v3;
    vertexPositions[4] = v4;
    vertexPositions[5] = v5;
    vertexPositions[6] = v6;
    vertexPositions[7] = v7;

    const float textureWidth = renderer != nullptr ? renderer->textureWidth : 64.0f;
    const float textureHeight = renderer != nullptr ? renderer->textureHeight : 32.0f;

    quadList[0] = new TexturedQuad(new PositionTextureVertex*[4]{v5, v1, v2, v6},
        textureOffsetX + sizeZ + sizeX, textureOffsetY + sizeZ,
        textureOffsetX + sizeZ + sizeX + sizeZ, textureOffsetY + sizeZ + sizeY,
        textureWidth, textureHeight);
    quadList[1] = new TexturedQuad(new PositionTextureVertex*[4]{v0, v4, v7, v3},
        textureOffsetX, textureOffsetY + sizeZ,
        textureOffsetX + sizeZ, textureOffsetY + sizeZ + sizeY,
        textureWidth, textureHeight);
    quadList[2] = new TexturedQuad(new PositionTextureVertex*[4]{v5, v4, v0, v1},
        textureOffsetX + sizeZ, textureOffsetY,
        textureOffsetX + sizeZ + sizeX, textureOffsetY + sizeZ,
        textureWidth, textureHeight);
    quadList[3] = new TexturedQuad(new PositionTextureVertex*[4]{v2, v3, v7, v6},
        textureOffsetX + sizeZ + sizeX, textureOffsetY + sizeZ,
        textureOffsetX + sizeZ + sizeX + sizeX, textureOffsetY,
        textureWidth, textureHeight);
    quadList[4] = new TexturedQuad(new PositionTextureVertex*[4]{v1, v0, v3, v2},
        textureOffsetX + sizeZ, textureOffsetY + sizeZ,
        textureOffsetX + sizeZ + sizeX, textureOffsetY + sizeZ + sizeY,
        textureWidth, textureHeight);
    quadList[5] = new TexturedQuad(new PositionTextureVertex*[4]{v4, v5, v6, v7},
        textureOffsetX + sizeZ + sizeX + sizeZ, textureOffsetY + sizeZ,
        textureOffsetX + sizeZ + sizeX + sizeZ + sizeX, textureOffsetY + sizeZ + sizeY,
        textureWidth, textureHeight);

    if (renderer != nullptr && renderer->mirror)
    {
        for (int i = 0; i < 6; ++i)
            quadList[i]->flipFace();
    }
}

ModelBox::~ModelBox()
{
    for (int i = 0; i < 6; ++i)
    {
        delete quadList[i];
        quadList[i] = nullptr;
    }
    for (int i = 0; i < 8; ++i)
    {
        delete vertexPositions[i];
        vertexPositions[i] = nullptr;
    }
}

void ModelBox::render(Tessellator* tessellator, float scale) const
{
    for (int i = 0; i < 6; ++i)
        quadList[i]->draw(tessellator, scale);
}

void ModelBox::emitInto(Tessellator* tessellator, float scale) const
{
    for (int i = 0; i < 6; ++i)
        quadList[i]->emitInto(tessellator, scale);
}

TexturedQuad* ModelBox::getQuad(int index) const
{
    return index >= 0 && index < 6 ? quadList[index] : nullptr;
}

#endif

ModelBox* ModelBox::setBoxName(const std::string& name)
{
    boxName = name;
    return this;
}


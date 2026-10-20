#include "TileEntitySignRenderer.h"
#include "platform/PlatformConfig.h"
#include "MathHelper.h"

#include "platform/RenderAPI.h"
#include "TileEntitySign.h"
#include "SignModel.h"
#include "Block.h"
#include "FontRenderer.h"
#include "ModelRenderer.h"
#include "RenderEngine.h"
#include "TileEntityRenderer.h"

#include <cstdint>
#include <cstring>

#if PLATFORM_DSI
namespace
{
// A sign's writing, kept as laid-out letters (RenderGlyph). Writing it out
// the general way costs a string conversion, a width lookup and four vertices
// of floating point arithmetic per letter, per line, per frame; a kept run
// goes to the 3D hardware as it is. Only the signs near enough to be read (see
// below) are written at all, so a few entries cover them, and a full sign is
// 60 letters: the whole table is under 8 KB and never touches the heap.
constexpr int kSignTexts = 16;
constexpr int kSignLetters = 60;

struct SignText
{
    const TileEntitySign *sign = nullptr;
    std::uint32_t hash = 0;
    std::uint32_t lastUse = 0;
    int count = 0;
    RenderGlyph letters[kSignLetters];
};

SignText g_signTexts[kSignTexts];
std::uint32_t g_signTextUse = 0;

std::uint32_t hashOfWriting(const TileEntitySign *sign)
{
    std::uint32_t hash = 2166136261u + static_cast<std::uint32_t>(sign->lineBeingEdited);
    for (int k = 0; k < 4; ++k)
    {
        for (const char c : sign->signText[k])
            hash = (hash ^ static_cast<std::uint8_t>(c)) * 16777619u;
        hash = (hash ^ 0xffu) * 16777619u;
    }
    return hash;
}

void forgetSignTexts()
{
    for (SignText &entry : g_signTexts)
        entry.sign = nullptr;
}
}

void TileEntitySignRenderer::onWorldChanged(World *world)
{
    (void)world;
    forgetSignTexts();
}
#endif

TileEntitySignRenderer::TileEntitySignRenderer()
    : signModel(new SignModel())
{
}

TileEntitySignRenderer::~TileEntitySignRenderer()
{
    delete signModel;
    signModel = nullptr;
}

bool TileEntitySignRenderer::renderTileEntitySignParts(TileEntitySign *tileentitysign, double d, double d1, double d2,
    bool renderStaticPart, bool renderDynamicPart)
{
    if (tileentitysign == nullptr)
        return false;

    Block *block = tileentitysign->getBlockType();
    renderPushMatrix();
    const float f1 = 0.6666667f;
    if (block == Block::signPost)
    {
        renderTranslate((float)d + 0.5f, (float)d1 + 0.75f * f1, (float)d2 + 0.5f);
        const float f2 = (float)(tileentitysign->getBlockMetadata() * 360) / 16.0f;
        renderRotate(-f2, 0.0f, 1.0f, 0.0f);
        signModel->signStick->showModel = true;
    }
    else
    {
        const int i = tileentitysign->getBlockMetadata();
        float f3 = 0.0f;
        if (i == 2) f3 = 180.0f;
        if (i == 4) f3 = 90.0f;
        if (i == 5) f3 = -90.0f;
        renderTranslate((float)d + 0.5f, (float)d1 + 0.75f * f1, (float)d2 + 0.5f);
        renderRotate(-f3, 0.0f, 1.0f, 0.0f);
        renderTranslate(0.0f, -0.3125f, -0.4375f);
        signModel->signStick->showModel = false;
    }

    if (renderStaticPart)
    {
        // Fires once per visible sign per frame in the normal case.
        static CachedTextureId cachedSignTextureId;
        renderBindTexture(cachedSignTextureId.get(tileEntityRenderer->renderEngine, "/item/sign.png"));
        renderPushMatrix();
        renderScale(f1, -f1, -f1);
        signModel->renderStaticPart();
        renderPopMatrix();
    }

#if PLATFORM_DSI
    // The writing is drawn only on signs near enough to read. On a screen 256
    // pixels wide a letter is under three pixels at six blocks, and every
    // letter is a polygon of the 2048 the DS draws in a frame, sent one vertex
    // at a time: a room of signs (a map's welcome hall) cost 45 ms a frame.
    //
    // Nor on signs outside the view: tile entities are not culled against it,
    // so the signs behind the player were written out in full as well. The
    // test is a cone of 60 degrees about the line of sight, wider than the
    // screen; a sign within a block and a half is always written.
    const float distanceSq = (float)(d * d + d1 * d1 + d2 * d2);
    if (distanceSq > 6.0f * 6.0f)
        renderDynamicPart = false;
    else if (renderDynamicPart && distanceSq > 1.5f * 1.5f)
    {
        static float forYaw = 1.0e9f, forPitch = 1.0e9f, lookX = 0.0f, lookY = 0.0f, lookZ = 1.0f;
        const float yaw = tileEntityRenderer->playerYaw, pitch = tileEntityRenderer->playerPitch;
        if (yaw != forYaw || pitch != forPitch)
        {
            forYaw = yaw;
            forPitch = pitch;
            const float yawRadians = yaw * 0.017453292f, pitchRadians = pitch * 0.017453292f;
            const float level = MathHelper::cos(pitchRadians);
            lookX = -MathHelper::sin(yawRadians) * level;
            lookY = -MathHelper::sin(pitchRadians);
            lookZ = MathHelper::cos(yawRadians) * level;
        }
        const float along = (float)d * lookX + (float)d1 * lookY + (float)d2 * lookZ;
        if (along <= 0.0f || along * along < 0.25f * distanceSq)
            renderDynamicPart = false;
    }
#endif

#if PLATFORM_DSI
    if (renderDynamicPart && tileentitysign->lineBeingEdited < 0 && tileentitysign->signText[0].empty() &&
        tileentitysign->signText[1].empty() && tileentitysign->signText[2].empty() && tileentitysign->signText[3].empty())
        renderDynamicPart = false; // nothing is written on it
#endif

    if (renderDynamicPart)
    {
        FontRenderer *fontrenderer = getFontRenderer();
        if (fontrenderer != nullptr)
        {
            const float f4 = (1.0f / 60.0f) * f1;
            renderTranslate(0.0f, 0.5f * f1, 0.07f * f1);
            renderScale(f4, -f4, f4);
            renderNormal3f(0.0f, 0.0f, -1.0f * f4);
            renderDepthMask(false);
#if PLATFORM_DSI
            // The letters as laid out last time, if this is still that writing.
            bool written = false;
            if (tileentitysign->lineBeingEdited < 0)
            {
                SignText *entry = nullptr;
                const std::uint32_t hash = hashOfWriting(tileentitysign);
                for (SignText &candidate : g_signTexts)
                {
                    if (candidate.sign == tileentitysign && candidate.hash == hash)
                        entry = &candidate;
                }
                if (entry == nullptr)
                {
                    RenderGlyph letters[kSignLetters];
                    int count = 0;
                    for (int k = 0; k < 4 && count >= 0; k++)
                    {
                        const std::string &line = tileentitysign->signText[k];
                        const int added = line.empty() ? 0 : fontrenderer->layoutGlyphRun(line,
                            -fontrenderer->getStringWidth(line) / 2, k * 10 - 20, 0, letters + count, kSignLetters - count);
                        count = added < 0 ? -1 : count + added;
                    }
                    // Styled or over-long writing (count < 0) is written out
                    // the general way below, and takes nobody's place here.
                    if (count >= 0)
                    {
                        entry = &g_signTexts[0];
                        for (SignText &candidate : g_signTexts)
                        {
                            if (entry->sign != nullptr && (candidate.sign == nullptr || candidate.lastUse < entry->lastUse))
                                entry = &candidate;
                        }
                        entry->sign = tileentitysign;
                        entry->hash = hash;
                        entry->count = count;
                        std::memcpy(entry->letters, letters, sizeof(RenderGlyph) * static_cast<std::size_t>(count));
                    }
                }
                if (entry != nullptr)
                {
                    entry->lastUse = ++g_signTextUse;
                    fontrenderer->drawGlyphRun(entry->letters, entry->count);
                    written = true;
                }
            }
            if (!written)
#endif
            for (int k = 0; k < 4; k++)
            {
                std::string s = tileentitysign->signText[k];
                if (k == tileentitysign->lineBeingEdited)
                    s = "> " + s + " <";

                int_t width;
                if (tileentitysign->cachedLineValid[k] && tileentitysign->cachedRenderedLine[k] == s)
                {
                    width = tileentitysign->cachedRenderedWidth[k];
                }
                else
                {
                    width = fontrenderer->getStringWidth(s);
                    tileentitysign->cachedRenderedLine[k] = s;
                    tileentitysign->cachedRenderedWidth[k] = width;
                    tileentitysign->cachedLineValid[k] = true;
                }
                fontrenderer->drawString(s, -width / 2, k * 10 - 20, 0);
            }
            renderDepthMask(true);
        }
    }

    renderColor4f(1.0f, 1.0f, 1.0f, 1.0f);
    renderPopMatrix();
    return true;
}

void TileEntitySignRenderer::renderTileEntitySignAt(TileEntitySign *tileentitysign, double d, double d1, double d2, float f)
{
    (void)f;
    (void)renderTileEntitySignParts(tileentitysign, d, d1, d2, true, true);
}

bool TileEntitySignRenderer::renderStaticPart(TileEntitySign *tileentitysign, double d, double d1, double d2)
{
    return renderTileEntitySignParts(tileentitysign, d, d1, d2, true, false);
}

void TileEntitySignRenderer::prepareStaticPart()
{
    if (signModel != nullptr)
        signModel->prepareStaticPart();
}

bool TileEntitySignRenderer::renderDynamicPart(TileEntitySign *tileentitysign, double d, double d1, double d2)
{
    return renderTileEntitySignParts(tileentitysign, d, d1, d2, false, true);
}

void TileEntitySignRenderer::renderTileEntityAt(TileEntity *tileentity, double d, double d1, double d2, float f)
{
    renderTileEntitySignAt(dynamic_cast<TileEntitySign *>(tileentity), d, d1, d2, f);
}

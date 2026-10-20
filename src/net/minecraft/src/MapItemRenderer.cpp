#include "MapItemRenderer.h"
#include "java/Arithmetic.h"

#include "platform/RenderAPI.h"
#include "MapData.h"
#include "MapColor.h"
#include "MapCoord.h"
#include "GameSettings.h"
#include "RenderEngine.h"
#include "Tessellator.h"
#include "FontRenderer.h"
#include "EntityPlayer.h"
#include "java/BufferedImage.h"
#include "platform/PlatformConfig.h"

#include <cstring>

namespace
{
#if PLATFORM_DSI
// The DS works out vertex positions in 20.12 fixed point: after the held
// map's scaling, vanilla's 0.01 lift is far below one step, so the map came
// out at the parchment's own depth and lost the (strictly less) depth test.
// 0.05 was still not enough; one map pixel (about 0.006 of a block in the
// hand) is, and cannot be seen.
constexpr float kMapLift = 1.0f;
constexpr float kIconLift = 2.0f;
#else
constexpr float kMapLift = 0.01f;
constexpr float kIconLift = 0.02f;
#endif
}

MapItemRenderer::MapItemRenderer(FontRenderer *fontrenderer, GameSettings *gamesettings, RenderEngine *renderengine) :
	textureId(0),
	gameSettings(gamesettings),
	fontRenderer(fontrenderer)
{
	BufferedImage mapTexture(128, 128);
	// DS: direct colour (32 KB of texture memory instead of 16). The paletted
	// format's palette is built from the first, empty upload and the map
	// never showed through it.
	textureId = renderengine->allocateAndSetupTexture(&mapTexture, PLATFORM_DSI != 0);
}

void MapItemRenderer::renderMap(EntityPlayer *entityplayer, RenderEngine *renderengine, MapData *mapdata)
{
	renderengine->bindTexture(textureId);

	// The texture is rebuilt only when the map's colours (or the anaglyph
	// setting) change, a row at a time: the whole picture as ints and again
	// as bytes was 128 KB, half of it allocated every frame.
	const bool anaglyph = gameSettings->anaglyph;
	if (mapdata != uploadedMap || anaglyph != uploadedAnaglyph ||
		std::memcmp(uploadedColors, mapdata->colors, sizeof(uploadedColors)) != 0)
	{
		uploadedMap = mapdata;
		uploadedAnaglyph = anaglyph;
		std::memcpy(uploadedColors, mapdata->colors, sizeof(uploadedColors));
		static unsigned char row[128 * 4];
		for (int_t y = 0; y < 128; ++y)
		{
			for (int_t x = 0; x < 128; ++x)
			{
				const int_t i = y * 128 + x;
				unsigned char *out = row + x * 4;
				byte_t byte0 = mapdata->colors[i];
				if (byte0 / 4 == 0)
				{
					out[0] = out[1] = out[2] = 0;
					out[3] = (unsigned char)((i + i / 128 & 1) * 8 + 16);
					continue;
				}
				int_t l = MapColor::mapColorArray[byte0 / 4]->colorValue;
				int_t i1 = byte0 & 3;
				int_t c = 220;
				if (i1 == 2) c = 255;
				if (i1 == 0) c = 180;
				int_t j1 = ((l >> 16) & 0xff) * c / 255;
				int_t k1 = ((l >> 8) & 0xff) * c / 255;
				int_t l1 = (l & 0xff) * c / 255;
				if (anaglyph)
				{
					int_t i2 = (j1 * 30 + k1 * 59 + l1 * 11) / 100;
					int_t j2 = (j1 * 30 + k1 * 70) / 100;
					int_t k2 = (j1 * 30 + l1 * 70) / 100;
					j1 = i2; k1 = j2; l1 = k2;
				}
				out[0] = (unsigned char)j1;
				out[1] = (unsigned char)k1;
				out[2] = (unsigned char)l1;
				out[3] = 0xff;
			}
			renderTextureSubImageRgba(0, 0, y, 128, 1, row);
		}
	}

	int_t j = 0;
	int_t k = 0;
	Tessellator *tessellator = &Tessellator::instance;
	float f = 0.0f;
	renderEnable(RenderCapability::Blend);
	renderBlendFunc(RenderBlendFactor::One, RenderBlendFactor::OneMinusSrcAlpha);
	renderDisable(RenderCapability::AlphaTest);
	// As in vanilla: f is an inset, not a colour (a black vertex colour made
	// the map black), and the map sits in front of the parchment it is drawn
	// on (at the same depth it lost the depth test and was not seen).
	tessellator->startDrawingQuads();
	tessellator->addVertexWithUV(j + 0 + f, k + 128 - f, -kMapLift, 0.0, 1.0);
	tessellator->addVertexWithUV(j + 128 - f, k + 128 - f, -kMapLift, 1.0, 1.0);
	tessellator->addVertexWithUV(j + 128 - f, k + 0 + f, -kMapLift, 1.0, 0.0);
	tessellator->addVertexWithUV(j + 0 + f, k + 0 + f, -kMapLift, 0.0, 0.0);
	tessellator->draw();

	// Cached rather than looked up fresh every frame a map is held/viewed --
	// same pattern/reasoning as this session's other texture-id-caching fixes.
	// CachedTextureId re-resolves itself if this id was ever invalidated by a
	// releaseTexture() call -- see its own comment in RenderEngine.h.
	static CachedTextureId cachedMapIconsTextureId;
	renderengine->bindTexture(cachedMapIconsTextureId.get(renderengine, "/misc/mapicons.png"));
	for (auto *mapcoord : mapdata->playersVisibleOnMap)
	{
		renderPushMatrix();
		renderTranslate((float)j + (float)mapcoord->centerX / 2.0f + 64.0f,
			(float)k + (float)mapcoord->centerZ / 2.0f + 64.0f, -kIconLift);
		renderRotate((float)(mapcoord->iconRotation * 360) / 16.0f, 0.0f, 0.0f, 1.0f);
		renderScale(4.0f, 4.0f, 3.0f);
		renderTranslate(-0.125f, 0.125f, 0.0f);

		float f1 = (float)(mapcoord->iconSize % 4 + 0) / 4.0f;
		float f2 = (float)(mapcoord->iconSize / 4 + 0) / 4.0f;
		float f3 = (float)(mapcoord->iconSize % 4 + 1) / 4.0f;
		float f4 = (float)(mapcoord->iconSize / 4 + 1) / 4.0f;

		tessellator->startDrawingQuads();
		tessellator->addVertexWithUV(-1.0, 1.0, 0.0, f1, f2);
		tessellator->addVertexWithUV(1.0, 1.0, 0.0, f3, f2);
		tessellator->addVertexWithUV(1.0, -1.0, 0.0, f3, f4);
		tessellator->addVertexWithUV(-1.0, -1.0, 0.0, f1, f4);
		tessellator->draw();
		renderPopMatrix();
	}

	renderPushMatrix();
	renderTranslate(0.0f, 0.0f, -0.04f);
	renderScale(1.0f, 1.0f, 1.0f);
	renderPopMatrix();

	renderEnable(RenderCapability::AlphaTest);
	renderDisable(RenderCapability::Blend);
}

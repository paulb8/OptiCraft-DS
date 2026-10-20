#pragma once

#include "java/Type.h"
#include <vector>

class FontRenderer;
class GameSettings;
class RenderEngine;
class MapData;
class EntityPlayer;
class Tessellator;

// net.minecraft.src.MapItemRenderer
class MapItemRenderer
{
public:
	MapItemRenderer(FontRenderer *fontrenderer, GameSettings *gamesettings, RenderEngine *renderengine);

	void renderMap(EntityPlayer *entityplayer, RenderEngine *renderengine, MapData *mapdata);

private:
	int_t textureId;
	// What the texture shows now (see renderMap).
	const MapData *uploadedMap = nullptr;
	bool uploadedAnaglyph = false;
	byte_t uploadedColors[16384];
	GameSettings *gameSettings;
	FontRenderer *fontRenderer;
};

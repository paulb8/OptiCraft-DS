#pragma once

#include <istream>
#include <vector>
#include "java/Type.h"

// net.minecraft.src.ColorizerGrass
class ColorizerGrass
{
public:
	static void setGrassBiomeColorizer(const std::vector<int_t> &ai);
	static int_t getGrassColor(double d, double d1);
	static int_t getGrassColorByIndex(int_t index);

#if defined(DSI_PLATFORM)
	// Streams a 256x256 colour map PNG into the compact grid (see
	// ColorizerCompactMap.h) without ever holding the full image.
	static bool loadGrassBiomeColorizer(std::istream &in);
#endif
#if !defined(DSI_PLATFORM)
private:
	static std::vector<int_t> grassBuffer;
#endif
};

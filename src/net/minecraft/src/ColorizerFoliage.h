#pragma once

#include <istream>
#include <vector>
#include "java/Type.h"

// net.minecraft.src.ColorizerFoliage
class ColorizerFoliage
{
public:
	static void setFoliageBiomeColorizer(const std::vector<int_t> &ai);
	static int_t getFoliageColor(double d, double d1);
	static int_t getFoliageColorByIndex(int_t index);
	static int_t getFoliageColorPine();
	static int_t getFoliageColorBirch();
	static int_t getFoliageColorBasic();
	static int_t getSpawnDelay();

#if defined(DSI_PLATFORM)
	// Streams a 256x256 colour map PNG into the compact grid (see
	// ColorizerCompactMap.h) without ever holding the full image.
	static bool loadFoliageBiomeColorizer(std::istream &in);
#endif
#if !defined(DSI_PLATFORM)
private:
	static std::vector<int_t> foliageBuffer;
#endif
};

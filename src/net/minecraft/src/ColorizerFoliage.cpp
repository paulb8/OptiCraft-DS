#include "ColorizerFoliage.h"
#include "platform/PlatformConfig.h"

// Fallback foliage tint (matches getFoliageColorBasic) used when
// /misc/foliagecolor.png cannot be decoded. Without it getFoliageColor() would
// index an all-zero buffer and oak leaves would render black.
static const int_t FOLIAGE_FALLBACK_COLOR = 0x48b518;

#if PLATFORM_DSI
// See ColorizerCompactMap.h: 8 KB of .bss instead of 256 KB of heap.
#include "ColorizerCompactMap.h"
static ColorizerCompactMap g_foliageMap{{}, false, FOLIAGE_FALLBACK_COLOR};

void ColorizerFoliage::setFoliageBiomeColorizer(const std::vector<int_t> &ai)
{
	g_foliageMap.set(ai, FOLIAGE_FALLBACK_COLOR);
}

bool ColorizerFoliage::loadFoliageBiomeColorizer(std::istream &in)
{
	return g_foliageMap.load(in, FOLIAGE_FALLBACK_COLOR);
}

int_t ColorizerFoliage::getFoliageColor(double d, double d1)
{
	d1 *= d;
	int_t i = (int_t)((1.0 - d) * 255.0);
	int_t j = (int_t)((1.0 - d1) * 255.0);
	return g_foliageMap.at(i, j);
}

int_t ColorizerFoliage::getFoliageColorByIndex(int_t index)
{
	return g_foliageMap.atIndex(index);
}
#else
std::vector<int_t> ColorizerFoliage::foliageBuffer(0x10000, FOLIAGE_FALLBACK_COLOR);

void ColorizerFoliage::setFoliageBiomeColorizer(const std::vector<int_t> &ai)
{
	// Only accept a full 256x256 colormap; see ColorizerGrass for rationale.
	if (ai.size() == 0x10000)
		foliageBuffer = ai;
	else
		foliageBuffer.assign(0x10000, FOLIAGE_FALLBACK_COLOR);
}

int_t ColorizerFoliage::getFoliageColor(double d, double d1)
{
	d1 *= d;
	int_t i = (int_t)((1.0 - d) * 255.0);
	int_t j = (int_t)((1.0 - d1) * 255.0);
	return foliageBuffer[j << 8 | i];
}

int_t ColorizerFoliage::getFoliageColorByIndex(int_t index)
{
	return foliageBuffer[index];
}
#endif

int_t ColorizerFoliage::getFoliageColorPine()
{
	return 0x619961;
}

int_t ColorizerFoliage::getFoliageColorBirch()
{
	return 0x80a755;
}

int_t ColorizerFoliage::getFoliageColorBasic()
{
	return 0x48b518;
}

int_t ColorizerFoliage::getSpawnDelay()
{
	return getFoliageColorBasic();
}

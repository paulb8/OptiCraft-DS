#pragma once

// Biome colour map storage for memory-starved targets.
//
// The desktop keeps each 256x256 colour map (grasscolor.png, foliagecolor.png)
// as 65536 32-bit ints: 256 KB apiece, allocated before main() even runs. On a
// 4 MB DS that is a fifth of the whole heap per map. This keeps a 64x64 grid of
// 15-bit colours instead (8 KB, in .bss, no heap at all). The maps are smooth
// gradients and the DS displays 15-bit colour anyway, so the loss is invisible.

#include <cstdint>
#include <istream>
#include <memory>
#include <new>
#include <vector>
#include "java/PngStreamDecoder.h"
#include "java/Type.h"

struct ColorizerCompactMap
{
	static constexpr int SHIFT = 2;                 // 256 -> 64 per axis
	static constexpr int SIDE = 256 >> SHIFT;
	std::uint16_t cells[SIDE * SIDE];
	bool loaded = false;
	int_t fallback = 0;

	static std::uint16_t pack(int_t rgb)
	{
		return (std::uint16_t)(((rgb >> 19) & 31) << 10 | ((rgb >> 11) & 31) << 5 | ((rgb >> 3) & 31));
	}

	static int_t unpack(std::uint16_t c)
	{
		const int_t r = (c >> 10) & 31, g = (c >> 5) & 31, b = c & 31;
		return (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
	}

	void set(const std::vector<int_t>& full, int_t fallbackColor)
	{
		fallback = fallbackColor;
		loaded = full.size() == 0x10000;
		if (!loaded)
			return;
		const int half = (1 << SHIFT) >> 1;
		for (int j = 0; j < SIDE; ++j)
			for (int i = 0; i < SIDE; ++i)
				cells[j * SIDE + i] = pack(full[((j << SHIFT) + half) << 8 | ((i << SHIFT) + half)]);
	}

	// Fills the grid straight from a decoding 256x256 PNG, keeping one sample
	// per 4x4 block as rows go by: no full-size image ever exists.
	struct RowLoader : PngRowSink
	{
		ColorizerCompactMap& map;
		std::unique_ptr<unsigned char[]> row;
		bool sized = false;
		explicit RowLoader(ColorizerCompactMap& m) : map(m) {}
		bool begin(int w, int h) override
		{
			sized = w == 256 && h == 256;
			if (!sized)
				return false;
			row.reset(new (std::nothrow) unsigned char[256 * 4]);
			return row != nullptr;
		}
		unsigned char* rowTarget(int) override { return row.get(); }
		void rowDone(int y) override
		{
			const int half = (1 << SHIFT) >> 1;
			if ((y & ((1 << SHIFT) - 1)) != half)
				return;
			for (int i = 0; i < SIDE; ++i)
			{
				const unsigned char* px = row.get() + ((i << SHIFT) + half) * 4;
				map.cells[(y >> SHIFT) * SIDE + i] = pack((int_t)px[0] << 16 | (int_t)px[1] << 8 | px[2]);
			}
		}
	};

	bool load(std::istream& in, int_t fallbackColor)
	{
		fallback = fallbackColor;
		RowLoader loader(*this);
		loaded = decodePngRows(in, loader, nullptr);
		return loaded;
	}

	// i, j are the desktop map's 0..255 coordinates.
	int_t at(int_t i, int_t j) const
	{
		if (!loaded)
			return fallback;
		return unpack(cells[((j & 255) >> SHIFT) * SIDE + ((i & 255) >> SHIFT)]);
	}

	int_t atIndex(int_t index) const { return at(index & 255, (index >> 8) & 255); }
};

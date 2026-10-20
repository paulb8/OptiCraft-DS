#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

#include "java/Type.h"

// 4 MB target: a chunk section's 4096 block IDs (their low bytes) in as few
// bits each as the section needs.
//
// A section rarely holds many kinds of block: stone, dirt, a couple of ores;
// air, leaves and logs; the handful of materials of a building. So the IDs are
// kept as indices into a small palette of the kinds actually present:
//
//   one kind (all air, all stone)   nothing but the palette      0 bytes
//   up to 2 kinds                   1 bit a block              512 bytes
//   up to 4                         2 bits                     1 KB
//   up to 16                        4 bits                     2 KB
//   more                            the plain byte array       4 KB
//
// Over stored worlds this is about half of the plain 4 KB a section: 10 KB a
// chunk instead of 21 in an ordinary world, 7.6 instead of 14.6 in a city.
//
// A write of a kind already in the palette changes an index in place. A new
// kind is added to the palette, widening the indices when it is full for
// their width; the seventeenth turns the array back into plain bytes. Code
// that wants the plain bytes asks for raw(), which unpacks; pack() packs again
// what has become packable (after a load, a bulk write, or enough edits).
class PackedBlockArray
{
public:
	static constexpr int kCount = 16 * 16 * 16;

	int_t get(int_t index) const
	{
		if (!plain.empty())
			return plain[(std::size_t)index] & 0xff;
		if (packed.empty())
			return palette[0];
		return palette[indexAt(index)];
	}

	void set(int_t index, int_t value)
	{
		const std::uint8_t wanted = (std::uint8_t)(value & 0xff);
		if (!plain.empty())
		{
			plain[(std::size_t)index] = (byte_t)wanted;
			return;
		}
		int entry = 0;
		while (entry < paletteSize && palette[entry] != wanted)
			++entry;
		if (entry == paletteSize)
		{
			if (paletteSize == kMaxKinds)
			{
				raw()[(std::size_t)index] = (byte_t)wanted;
				return;
			}
			const int neededShift = paletteSize < 2 ? 0 : paletteSize < 4 ? 1 : 2; // for one kind more
			if (packed.empty())
				packed.assign((std::size_t)kCount >> 3, 0); // one bit each, all the kind there was
			else if (neededShift > shift)
				widen(neededShift);
			palette[paletteSize++] = wanted;
		}
		else if (packed.empty())
			return; // the one kind there is
		putIndex(index, entry);
	}

	// The plain bytes, unpacking if need be. Writes through them are seen.
	std::vector<byte_t> &raw()
	{
		if (plain.empty())
		{
			std::vector<byte_t> bytes = copyBytes();
			std::vector<byte_t>().swap(packed);
			plain.swap(bytes);
			palette[0] = 0;
			paletteSize = 1;
		}
		return plain;
	}

	// The plain bytes as a copy, leaving the array as it is.
	std::vector<byte_t> copyBytes() const
	{
		if (!plain.empty())
			return plain;
		std::vector<byte_t> bytes((std::size_t)kCount, (byte_t)palette[0]);
		if (!packed.empty())
			for (int index = 0; index < kCount; ++index)
				bytes[(std::size_t)index] = (byte_t)palette[indexAt(index)];
		return bytes;
	}

	void adopt(std::vector<byte_t> bytes)
	{
		std::vector<byte_t>().swap(packed);
		plain = std::move(bytes);
		palette[0] = 0;
		paletteSize = 1;
		if (plain.empty())
			return;
		pack();
	}

	// Packs plain bytes that hold 16 kinds or fewer.
	void pack()
	{
		if (plain.empty())
			return;
		std::uint32_t seen[8] = {};
		for (const byte_t value : plain)
			seen[(value & 0xff) >> 5] |= (std::uint32_t)1 << (value & 31);
		int kinds = 0;
		for (const std::uint32_t word : seen)
			kinds += __builtin_popcount(word);
		if (kinds > kMaxKinds)
			return;
		std::uint8_t entryOf[256];
		int next = 0;
		for (int value = 0; value < 256; ++value)
			if (seen[value >> 5] & ((std::uint32_t)1 << (value & 31)))
			{
				entryOf[value] = (std::uint8_t)next;
				palette[next++] = (std::uint8_t)value;
			}
		paletteSize = (std::uint8_t)kinds;
		std::vector<byte_t> bytes;
		bytes.swap(plain);
		std::vector<byte_t>().swap(packed);
		if (kinds == 1)
			return;
		shift = (std::uint8_t)(kinds <= 2 ? 0 : kinds <= 4 ? 1 : 2);
		packed.assign((std::size_t)kCount >> (3 - shift), 0);
		for (int index = 0; index < kCount; ++index)
			putIndex(index, entryOf[bytes[(std::size_t)index] & 0xff]);
	}

	bool isPlain() const { return !plain.empty(); }
	// True while every block is the same kind (nothing stored but the palette).
	bool isOneKind() const { return plain.empty() && packed.empty(); }
	bool isAllZero() const { return isOneKind() && palette[0] == 0; }
	std::size_t storedBytes() const { return plain.size() + packed.size(); }

	// How many blocks there are of each kind (0-255); `counts` is added to.
	void countKinds(int counts[256]) const
	{
		if (!plain.empty())
		{
			for (const byte_t value : plain)
				++counts[value & 0xff];
			return;
		}
		if (packed.empty())
		{
			counts[palette[0]] += kCount;
			return;
		}
		int perEntry[kMaxKinds] = {};
		for (int index = 0; index < kCount; ++index)
			++perEntry[indexAt(index)];
		for (int entry = 0; entry < paletteSize; ++entry)
			counts[palette[entry]] += perEntry[entry];
	}

	// Every block of kind `from` becomes `to`.
	void replaceKind(int_t from, int_t to)
	{
		if (!plain.empty())
		{
			for (byte_t &value : plain)
				if ((value & 0xff) == from)
					value = (byte_t)to;
			return;
		}
		// Two palette entries may then name one kind; reads do not mind, and
		// a write finds the first.
		for (int entry = 0; entry < paletteSize; ++entry)
			if (palette[entry] == from)
				palette[entry] = (std::uint8_t)to;
	}

private:
	static constexpr int kMaxKinds = 16;

	// shift is log2 of the bits an index takes: 0, 1 or 2.
	int indexAt(int_t index) const
	{
		const int perByteShift = 3 - shift;
		const std::uint8_t b = (std::uint8_t)packed[(std::size_t)(index >> perByteShift)];
		return (b >> ((index & ((1 << perByteShift) - 1)) << shift)) & ((1 << (1 << shift)) - 1);
	}

	void putIndex(int_t index, int entry)
	{
		const int perByteShift = 3 - shift;
		const int at = (index & ((1 << perByteShift) - 1)) << shift;
		const int mask = ((1 << (1 << shift)) - 1) << at;
		byte_t &b = packed[(std::size_t)(index >> perByteShift)];
		b = (byte_t)(((std::uint8_t)b & ~mask) | (entry << at));
	}

	void widen(int newShift)
	{
		std::vector<byte_t> old;
		old.swap(packed);
		const int oldShift = shift;
		packed.assign((std::size_t)kCount >> (3 - newShift), 0);
		for (int index = 0; index < kCount; ++index)
		{
			shift = (std::uint8_t)oldShift;
			const int perByteShift = 3 - oldShift;
			const std::uint8_t b = (std::uint8_t)old[(std::size_t)(index >> perByteShift)];
			const int entry = (b >> ((index & ((1 << perByteShift) - 1)) << oldShift)) & ((1 << (1 << oldShift)) - 1);
			shift = (std::uint8_t)newShift;
			putIndex(index, entry);
		}
	}

	std::vector<byte_t> plain;  // 4096 bytes, or empty while packed
	std::vector<byte_t> packed; // the indices, or empty while plain or of one kind
	std::uint8_t palette[kMaxKinds] = {};
	std::uint8_t paletteSize = 1; // palette[0] is 0, air: a new array is all air
	std::uint8_t shift = 0;
};

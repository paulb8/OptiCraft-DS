#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

#include "java/Type.h"

// net.minecraft.src.NibbleArray
#if defined(DSI_PLATFORM)

// 4 MB target: a nibble array that only stores the parts of itself that are
// not all one value.
//
// A chunk section carries three of these (metadata, block light, sky light) at
// 2 KB each, next to its 4 KB of block IDs, and most of what is in them is
// runs of one value: metadata is zero wherever there is only stone, dirt or
// air, block light is zero wherever no torch reaches, sky light is 0 under
// ground and 15 in open air. The array is treated as 16 equal slices; for a
// section's arrays (y << 8 | z << 4 | x) a slice is one 16x16 layer of blocks.
// A slice whose entries are all equal is just that value in `slices`; only
// the others have bytes in `storage`, in the order they came to need them.
// Measured over stored worlds this is 40% of the plain arrays in an ordinary
// world and 68% in a densely built one, where the earlier all-or-nothing rule
// (2 KB the moment one entry differs) kept 100% of most of them.
//
// The byte vector is not public on this target, so code that wants the raw
// bytes has to say so with materialized(), which stores every slice, in
// order. compact() drops the slices that are uniform again (after bulk
// writes, a load, or a save that had to materialize).
class NibbleArray
{
public:
	explicit NibbleArray(int_t size)
		: byteCount((std::uint32_t)(size >> 1)), depthBits(4), depthBitsPlusFour(8)
	{
		layOut();
	}

	explicit NibbleArray(std::vector<byte_t> bytes)
		: byteCount((std::uint32_t)bytes.size()), depthBits(4), depthBitsPlusFour(8)
	{
		layOut();
		adopt(std::move(bytes));
	}

	NibbleArray(int_t size, int_t depthBitsIn)
		: byteCount((std::uint32_t)(size >> 1)), depthBits((std::uint8_t)depthBitsIn), depthBitsPlusFour((std::uint8_t)(depthBitsIn + 4))
	{
		layOut();
	}

	NibbleArray(std::vector<byte_t> bytes, int_t depthBitsIn)
		: byteCount((std::uint32_t)bytes.size()), depthBits((std::uint8_t)depthBitsIn), depthBitsPlusFour((std::uint8_t)(depthBitsIn + 4))
	{
		layOut();
		adopt(std::move(bytes));
	}

	int_t getNibble(int_t i, int_t j, int_t k) const { return read(i << 11 | k << 7 | j); }
	void setNibble(int_t i, int_t j, int_t k, int_t l) { write(i << 11 | k << 7 | j, l); }
	int_t get(int_t x, int_t y, int_t z) const { return read(y << depthBitsPlusFour | z << depthBits | x); }
	void set(int_t x, int_t y, int_t z, int_t value) { write(y << depthBitsPlusFour | z << depthBits | x, value); }

	bool isValid() const { return true; }

	// Every entry becomes `value`; releases the byte storage.
	void fill(int_t value)
	{
		for (std::uint8_t &slice : slices)
			slice = (std::uint8_t)(value & 0xf);
		std::vector<byte_t>().swap(storage);
	}

	// Raw bytes in their natural order, allocating what is not stored.
	std::vector<byte_t> &materialized()
	{
		if (!isRaw())
		{
			std::vector<byte_t> raw = copyBytes();
			storage.swap(raw);
			for (int slice = 0; slice < sliceCount; ++slice)
				slices[slice] = (std::uint8_t)(kStored + slice);
		}
		return storage;
	}

	// A copy of the raw bytes that leaves this array's own storage as it is.
	std::vector<byte_t> copyBytes() const
	{
		std::vector<byte_t> raw(byteCount);
		const std::size_t sliceBytes = sliceSize();
		for (int slice = 0; slice < sliceCount; ++slice)
		{
			const std::uint8_t state = slices[slice];
			if (state >= kStored)
				std::copy_n(storage.begin() + ((std::size_t)(state - kStored) << sliceShift), sliceBytes, raw.begin() + ((std::size_t)slice << sliceShift));
			else
				std::fill_n(raw.begin() + ((std::size_t)slice << sliceShift), sliceBytes, (byte_t)(state | state << 4));
		}
		return raw;
	}

	// Releases the bytes of every slice whose entries are all equal.
	void compact()
	{
		if (storage.empty())
			return;
		const std::size_t sliceBytes = sliceSize();
		int stored = 0;
		bool dropped = false;
		for (int slice = 0; slice < sliceCount; ++slice)
		{
			if (slices[slice] < kStored)
				continue;
			const byte_t *bytes = storage.data() + ((std::size_t)(slices[slice] - kStored) << sliceShift);
			const byte_t first = bytes[0];
			bool same = (first & 0xf) == ((first >> 4) & 0xf);
			for (std::size_t i = 1; same && i < sliceBytes; ++i)
				same = bytes[i] == first;
			if (same)
			{
				slices[slice] = (std::uint8_t)(first & 0xf);
				dropped = true;
			}
			else
				++stored;
		}
		if (!dropped)
			return;
		// Close the gaps: what is still stored, in slice order, exactly sized.
		std::vector<byte_t> kept;
		kept.reserve((std::size_t)stored << sliceShift);
		for (int slice = 0; slice < sliceCount; ++slice)
		{
			if (slices[slice] < kStored)
				continue;
			const byte_t *bytes = storage.data() + ((std::size_t)(slices[slice] - kStored) << sliceShift);
			slices[slice] = (std::uint8_t)(kStored + (kept.size() >> sliceShift));
			kept.insert(kept.end(), bytes, bytes + sliceBytes);
		}
		storage.swap(kept);
	}

	// True while every entry is equal and nothing is stored.
	bool isUniform() const
	{
		if (!storage.empty())
			return false;
		for (int slice = 1; slice < sliceCount; ++slice)
			if (slices[slice] != slices[0])
				return false;
		return true;
	}
	std::size_t sizeBytes() const { return byteCount; }
	// Heap bytes held right now.
	std::size_t storedBytes() const { return storage.size(); }

private:
	static constexpr int kMaxSlices = 16;
	static constexpr std::uint8_t kStored = 16; // slices[] values from here up: stored, at (value - kStored) << sliceShift

	// Sixteen slices when the size allows it, otherwise the whole array is one.
	void layOut()
	{
		sliceCount = 1;
		sliceShift = 31;
		if (byteCount >= kMaxSlices && (byteCount & (byteCount - 1)) == 0)
		{
			sliceCount = kMaxSlices;
			sliceShift = 0;
			while (((std::uint32_t)kMaxSlices << sliceShift) < byteCount)
				++sliceShift;
		}
		for (std::uint8_t &slice : slices)
			slice = 0;
	}

	void adopt(std::vector<byte_t> bytes)
	{
		storage = std::move(bytes);
		if (storage.empty())
			return;
		for (int slice = 0; slice < sliceCount; ++slice)
			slices[slice] = (std::uint8_t)(kStored + slice);
		compact();
	}

	std::size_t sliceSize() const { return sliceCount == 1 ? byteCount : (std::size_t)1 << sliceShift; }

	bool isRaw() const
	{
		if (storage.size() != byteCount)
			return false;
		for (int slice = 0; slice < sliceCount; ++slice)
			if (slices[slice] != kStored + slice)
				return false;
		return true;
	}

	int_t read(int_t index) const
	{
		const std::uint32_t byteIndex = (std::uint32_t)index >> 1;
		const std::uint8_t state = slices[sliceCount == 1 ? 0 : byteIndex >> sliceShift];
		if (state < kStored)
			return state;
		const std::size_t within = sliceCount == 1 ? byteIndex : byteIndex & (((std::uint32_t)1 << sliceShift) - 1);
		const byte_t b = storage[((std::size_t)(state - kStored) << (sliceCount == 1 ? 0 : sliceShift)) + within];
		return (index & 1) == 0 ? b & 0xf : (b >> 4) & 0xf;
	}

	void write(int_t index, int_t value)
	{
		const std::uint32_t byteIndex = (std::uint32_t)index >> 1;
		const int slice = sliceCount == 1 ? 0 : (int)(byteIndex >> sliceShift);
		const std::size_t sliceBytes = sliceSize();
		std::uint8_t state = slices[slice];
		if (state < kStored)
		{
			if ((value & 0xf) == state)
				return;
			// This slice needs its bytes from now on: at the end of the store,
			// which grows by exactly one slice.
			const std::size_t at = storage.size();
			storage.reserve(at + sliceBytes);
			storage.resize(at + sliceBytes, (byte_t)(state | state << 4));
			state = (std::uint8_t)(kStored + at / sliceBytes);
			slices[slice] = state;
		}
		const std::size_t within = sliceCount == 1 ? byteIndex : byteIndex & (sliceBytes - 1);
		byte_t &b = storage[(std::size_t)(state - kStored) * sliceBytes + within];
		if ((index & 1) == 0)
			b = (byte_t)((b & 0xf0) | (value & 0xf));
		else
			b = (byte_t)((b & 0xf) | (value & 0xf) << 4);
	}

	std::vector<byte_t> storage; // the stored slices, one after another
	std::uint32_t byteCount;
	std::uint8_t slices[kMaxSlices]; // per slice: its one value (0-15), or kStored + where its bytes are
	std::uint8_t sliceCount;
	std::uint8_t sliceShift; // log2 of a slice's size in bytes
	std::uint8_t depthBits;
	std::uint8_t depthBitsPlusFour;
};

#else

class NibbleArray
{
public:
	// Beta 1.7.3 storage keeps Y as the least-significant coordinate. Existing
	// Chunk callers use getNibble()/setNibble(), which retain that layout.
	explicit NibbleArray(int_t size)
		: data((size_t)(size >> 1), 0)
		, depthBits(4)
		, depthBitsPlusFour(8)
	{
	}

	explicit NibbleArray(std::vector<byte_t> bytes)
		: data(std::move(bytes))
		, depthBits(4)
		, depthBitsPlusFour(8)
	{
	}

	// Minecraft 1.2.5 section storage uses a configurable depth-bit layout.
	NibbleArray(int_t size, int_t depthBitsIn)
		: data((size_t)(size >> 1), 0)
		, depthBits(depthBitsIn)
		, depthBitsPlusFour(depthBitsIn + 4)
	{
	}

	NibbleArray(std::vector<byte_t> bytes, int_t depthBitsIn)
		: data(std::move(bytes))
		, depthBits(depthBitsIn)
		, depthBitsPlusFour(depthBitsIn + 4)
	{
	}

	int_t getNibble(int_t i, int_t j, int_t k) const
	{
		int_t l = i << 11 | k << 7 | j;
		int_t i1 = l >> 1;
		int_t j1 = l & 1;
		if (j1 == 0)
			return data[(size_t)i1] & 0xf;
		else
			return (data[(size_t)i1] >> 4) & 0xf;
	}

	void setNibble(int_t i, int_t j, int_t k, int_t l)
	{
		int_t i1 = i << 11 | k << 7 | j;
		int_t j1 = i1 >> 1;
		int_t k1 = i1 & 1;
		if (k1 == 0)
			data[(size_t)j1] = (byte_t)(data[(size_t)j1] & 0xf0 | l & 0xf);
		else
			data[(size_t)j1] = (byte_t)(data[(size_t)j1] & 0xf | (l & 0xf) << 4);
	}

	int_t get(int_t x, int_t y, int_t z) const
	{
		int_t index = y << depthBitsPlusFour | z << depthBits | x;
		int_t byteIndex = index >> 1;
		int_t nibbleIndex = index & 1;
		return nibbleIndex == 0
			? data[(size_t)byteIndex] & 0xf
			: (data[(size_t)byteIndex] >> 4) & 0xf;
	}

	void set(int_t x, int_t y, int_t z, int_t value)
	{
		int_t index = y << depthBitsPlusFour | z << depthBits | x;
		int_t byteIndex = index >> 1;
		int_t nibbleIndex = index & 1;
		if (nibbleIndex == 0)
			data[(size_t)byteIndex] = (byte_t)(data[(size_t)byteIndex] & 0xf0 | value & 0xf);
		else
			data[(size_t)byteIndex] = (byte_t)(data[(size_t)byteIndex] & 0xf | (value & 0xf) << 4);
	}

	bool isValid() const { return true; }

	// Shared spellings with the compact DS implementation above.
	void fill(int_t value) { std::fill(data.begin(), data.end(), (byte_t)((value & 0xf) | (value & 0xf) << 4)); }
	std::vector<byte_t> &materialized() { return data; }
	std::vector<byte_t> copyBytes() const { return data; }
	void compact() {}
	std::size_t sizeBytes() const { return data.size(); }

	std::vector<byte_t> data;

private:
	int_t depthBits;
	int_t depthBitsPlusFour;
};

#endif

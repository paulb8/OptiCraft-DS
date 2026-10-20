#pragma once

#include <cstdint>
#include <vector>

#include "platform/PlatformConfig.h"

#include "NBTBase.h"

// net.minecraft.src.NBTTagList
class NBTTagList : public NBTBase
{
public:
	NBTTagList();
	~NBTTagList() override;

	void writeTagContents(std::ostream &dataoutput) override;
	void readTagContents(std::istream &datainput) override;
	byte_t getType() override;
	NBTBase *copy() override;
	bool equals(NBTBase *other) override;
	int_t hashCode() override;
	jstring toString() override;

	void setTag(NBTBase *nbtbase);
	void appendTag(NBTBase *nbtbase) { setTag(nbtbase); }
	NBTBase *tagAt(int_t i);
	int_t tagCount();

#if PLATFORM_DSI
	// A chunk's "TileTicks" list (scheduled block updates) is read into this
	// instead of into tags: x, y, z, block id, delay per entry, and tagCount()
	// stays 0. As tags an entry is a compound of five named ints, some 480
	// bytes of heap; a chunk on the edge of flowing water saved by a PC
	// carries hundreds (699 seen: 340 KB, more than a DS Lite has spare).
	std::vector<std::int32_t> packedTileTicks;
#endif

private:
	void clearTags();

	std::vector<NBTBase *> tagList;
	byte_t tagType = 0;
};

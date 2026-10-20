#pragma once

#include "java/Type.h"

class World;
class Chunk;

enum class ChunkLoadStatus
{
	Missing,
	Loaded,
	ReadError
};

// net.minecraft.src.IChunkLoader
class IChunkLoader
{
public:
	virtual ~IChunkLoader() = default;
	virtual Chunk *loadChunk(World *world, int_t i, int_t j,
		ChunkLoadStatus *status = nullptr) = 0;
	virtual void saveChunk(World *world, Chunk *chunk) = 0;
	virtual void saveExtraChunkData(World *world, Chunk *chunk) = 0;
	virtual void addRandomArmor() = 0;
	virtual void chunkTick() { addRandomArmor(); }
	virtual void saveExtraData() = 0;

	// A save spread over several calls, for platforms where writing one chunk
	// in one go is a visible stall. beginSlicedSave() starts on a chunk,
	// continueSlicedSave(budgetUs) works for about that long (to the end when
	// budgetUs <= 0) and returns true once the chunk is in its region file;
	// takeSlicedSaveChunk() then hands the chunk back. One task at a time.
	// cancelSlicedSave() drops the task with nothing written.
	virtual bool beginSlicedSave(World *, Chunk *) { return false; }
	virtual bool continueSlicedSave(long_t) { return false; }
	virtual bool hasSlicedSaveTask() const { return false; }
	virtual Chunk *slicedSaveChunk() const { return nullptr; }
	virtual void cancelSlicedSave() {}
	virtual void finishSlicedSaveNow() {}
	virtual Chunk *takeSlicedSaveChunk() { return nullptr; }
};

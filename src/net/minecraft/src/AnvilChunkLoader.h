#pragma once

#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include "ChunkCoordIntPair.h"
#include "IChunkLoader.h"
#include "IThreadedFileIO.h"

class AnvilChunkLoaderPending;
class NBTTagCompound;

// net.minecraft.src.AnvilChunkLoader
class AnvilChunkLoader : public IChunkLoader, public IThreadedFileIO
{
public:
    explicit AnvilChunkLoader(const std::string &worldDir, bool readOnly = false);
    ~AnvilChunkLoader() override;

    Chunk *loadChunk(World *world, int_t x, int_t z,
                     ChunkLoadStatus *status = nullptr) override;
    // Whether loadChunk() would find data for this chunk: queued for writing
    // or already in its region file. Lets the streaming provider hand only
    // genuinely new terrain to the generation worker, which has no loader of
    // its own and would otherwise generate over a saved chunk.
    bool isChunkSaved(int_t x, int_t z);
    void saveChunk(World *world, Chunk *chunk) override;
    void saveExtraChunkData(World *world, Chunk *chunk) override;
    void addRandomArmor() override;
    void chunkTick() override;
    void saveExtraData() override;
    bool writeNextIO() override;
#if PLATFORM_DSI
    // See IChunkLoader. A step is one section's block bytes or its nibble
    // arrays; the chunk's entities, tile entities and so on are taken when
    // the task begins.
    bool beginSlicedSave(World *world, Chunk *chunk) override;
    bool continueSlicedSave(long_t budgetUs) override;
    bool hasSlicedSaveTask() const override;
    Chunk *slicedSaveChunk() const override;
    void cancelSlicedSave() override;
    void finishSlicedSaveNow() override;
    Chunk *takeSlicedSaveChunk() override;
#endif

private:
    Chunk *loadChunkFromCompound(World *world, int_t expectedX, int_t expectedZ,
                                 NBTTagCompound *root, ChunkLoadStatus *status);
    Chunk *readChunkFromLevel(World *world, NBTTagCompound *level);
    // withSections false leaves out the "Sections" list, which is nearly all
    // of a chunk's bytes: the DS save streams the sections straight out of the
    // chunk instead (saveChunkStreaming()).
    void writeChunkToLevel(Chunk *chunk, World *world, NBTTagCompound *level, bool withSections = true);
#if PLATFORM_DSI
    bool saveChunkStreaming(World *world, Chunk *chunk);
    struct SlicedSave;
    SlicedSave *sliced = nullptr;
    Chunk *slicedDone = nullptr; // written, waiting for takeSlicedSaveChunk()
    // 0 more to do, 1 written, -1 failed (nothing written).
    int slicedStep();
#endif
    void queueChunkToSave(const ChunkCoordIntPair &position, std::vector<byte_t> serialized);
    void writePendingChunk(AnvilChunkLoaderPending *pending);
    bool copyPendingChunkData(const ChunkCoordIntPair &position, std::vector<byte_t> &out);

    std::string worldDir;
    bool storageDisabled;
    bool readOnly;
    std::vector<byte_t> readScratch;
    std::vector<byte_t> writeScratch;

    std::vector<AnvilChunkLoaderPending *> pendingSaves;
    std::unordered_set<ChunkCoordIntPair, ChunkCoordIntPairValueHash, ChunkCoordIntPairValueEqual> pendingCoordinates;
    std::mutex pendingMutex;
};

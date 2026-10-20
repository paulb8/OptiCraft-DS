#include "java/System.h"
#include "platform/WorkProfiler.h"
#include "platform/ExtendedProfiler.h"
#include "AnvilChunkLoader.h"

#include <algorithm>
#include <cstring>
#include <memory>
#include <streambuf>
#include <stdexcept>
#include <utility>

#include "platform/Log.h"
#include "platform/ZlibTuning.h"
#include <zlib.h>
#include "platform/chunks/ChunkMemoryPolicy.h"
#include "Block.h"
#include "AnvilChunkLoaderPending.h"
#include "Chunk.h"
#include "CompressedStreamTools.h"
#include "Entity.h"
#include "EntityList.h"
#include "ExtendedBlockStorage.h"
#include "IMob.h"
#include "NBTTagCompound.h"
#include "NBTTagList.h"
#include "NextTickListEntry.h"
#include "RegionFile.h"
#include "RegionFileCache.h"
#include "TileEntity.h"
#include "ThreadedFileIOBase.h"
#include "World.h"
#include "WorldHeight.h"
#include "java/Arithmetic.h"
#include "WorldInfo.h"
#include "WorldProvider.h"
#ifdef PS2_PLATFORM
#include "ps2/storage/save/Ps2SaveFileSystem.h"
#endif

#if PLATFORM_DSI
#include <istream>

namespace
{
// Reads a stored chunk (gzip or zlib) as a stream, inflating a kilobyte at a
// time as the NBT reader asks for more. The counterpart of DeflateSink below.
class InflateSource : public std::streambuf
{
public:
    InflateSource(const byte_t *data, std::size_t size, bool gzip)
    {
        zs.next_in = const_cast<Bytef *>(reinterpret_cast<const Bytef *>(data));
        zs.avail_in = static_cast<uInt>(size);
        // 0 = take the window size from the zlib header, so a chunk this port
        // wrote (4 KB window) does not get the full 32 KB one. gzip has no
        // such field.
        ready = inflateInit2(&zs, gzip ? 16 + MAX_WBITS : 0) == Z_OK;
        bad = !ready;
    }

    ~InflateSource() override
    {
        if (ready)
            inflateEnd(&zs);
    }

    bool failed() const { return bad; }

protected:
    int_type underflow() override
    {
        if (gptr() < egptr())
            return traits_type::to_int_type(*gptr());
        if (bad || finished)
            return traits_type::eof();

        zs.next_out = reinterpret_cast<Bytef *>(buffer);
        zs.avail_out = sizeof(buffer);
        const int result = inflate(&zs, Z_NO_FLUSH);
        if (result == Z_STREAM_END)
            finished = true;
        else if (result != Z_OK)
            bad = true;
        const std::size_t produced = sizeof(buffer) - zs.avail_out;
        if (produced == 0)
        {
            // Out of input before the end of the stream: a truncated chunk.
            if (!finished)
                bad = true;
            return traits_type::eof();
        }
        setg(buffer, buffer, buffer + produced);
        return traits_type::to_int_type(*gptr());
    }

private:
    z_stream zs{};
    char buffer[1024];
    bool ready = false;
    bool bad = false;
    bool finished = false;
};
}
#endif

namespace
{
static bool isStorageDisabledPath(const std::string &path)
{
#ifdef PS2_PLATFORM
    return Ps2SaveFileSystem::isDisabledPath(path);
#else
    (void)path;
    return false;
#endif
}

class VectorInputBuffer : public std::streambuf
{
public:
    explicit VectorInputBuffer(std::vector<byte_t> &bytes)
    {
        char *begin = reinterpret_cast<char *>(bytes.data());
        setg(begin, begin, begin + bytes.size());
    }
};

class VectorInputStream : public std::istream
{
public:
    explicit VectorInputStream(std::vector<byte_t> &bytes)
        : std::istream(nullptr), buffer(bytes)
    {
        rdbuf(&buffer);
    }
private:
    VectorInputBuffer buffer;
};

class VectorOutputBuffer : public std::streambuf
{
public:
    explicit VectorOutputBuffer(std::vector<byte_t> &bytes) : bytes(bytes)
    {
        bytes.clear();
    }

protected:
    int_type overflow(int_type ch) override
    {
        if (traits_type::eq_int_type(ch, traits_type::eof()))
            return traits_type::not_eof(ch);
        bytes.push_back((byte_t)ch);
        return ch;
    }

    std::streamsize xsputn(const char *src, std::streamsize count) override
    {
        if (count > 0)
        {
            bytes.insert(bytes.end(), reinterpret_cast<const byte_t *>(src),
                         reinterpret_cast<const byte_t *>(src) + count);
        }
        return count;
    }

private:
    std::vector<byte_t> &bytes;
};

class VectorOutputStream : public std::ostream
{
public:
    explicit VectorOutputStream(std::vector<byte_t> &bytes)
        : std::ostream(nullptr), buffer(bytes)
    {
        rdbuf(&buffer);
    }
private:
    VectorOutputBuffer buffer;
};
}

AnvilChunkLoader::AnvilChunkLoader(const std::string &worldDir, bool readOnlyValue)
    : worldDir(worldDir), storageDisabled(isStorageDisabledPath(worldDir)), readOnly(readOnlyValue)
{
}

AnvilChunkLoader::~AnvilChunkLoader()
{
#if PLATFORM_DSI
    delete sliced;
#endif
    ThreadedFileIOBase::threadedIOInstance.waitForFinish();
    std::lock_guard<std::mutex> guard(pendingMutex);
    for (AnvilChunkLoaderPending *pending : pendingSaves)
        delete pending;
    pendingSaves.clear();
    pendingCoordinates.clear();
}

Chunk *AnvilChunkLoader::loadChunk(World *world, int_t x, int_t z, ChunkLoadStatus *status)
{
    if (status != nullptr)
        *status = ChunkLoadStatus::Missing;

    try
    {
        const ChunkCoordIntPair position(x, z);
        std::vector<byte_t> pendingBytes;
        if (copyPendingChunkData(position, pendingBytes))
        {
            VectorInputStream pendingStream(pendingBytes);
            std::unique_ptr<NBTTagCompound> pending;
            {
                PlatformLoadWorkScope nbtWork(PlatformLoadWork::Nbt);
                pending.reset(CompressedStreamTools::readCompound(pendingStream));
            }
            return loadChunkFromCompound(world, x, z, pending.get(), status);
        }

        if (storageDisabled)
            return nullptr;

        std::shared_ptr<RegionFile> region = RegionFileCache::acquireRegionFile(
            worldDir, x, z, RegionFileCache::Format::Anvil, readOnly);
        RegionFile::ReadStatus readStatus = RegionFile::ReadStatus::Missing;
#if PLATFORM_DSI
        // The chunk is inflated straight into the NBT reader. Inflating it
        // into one buffer first costs 64 KB up front, 192 KB while that buffer
        // doubles, and it stays allocated while the tag tree and then the
        // chunk are built from it; this way only the stored (compressed) bytes
        // and a kilobyte of inflate output exist besides the tree itself.
        byte_t storedVersion = 0;
        if (!region->getChunkData(x & 31, z & 31, readScratch, &readStatus, &storedVersion))
        {
            if (status != nullptr && readStatus != RegionFile::ReadStatus::Missing)
                *status = ChunkLoadStatus::ReadError;
            return nullptr;
        }

        std::unique_ptr<NBTTagCompound> root;
        {
            PlatformLoadWorkScope nbtWork(PlatformLoadWork::Nbt);
            InflateSource source(readScratch.data(), readScratch.size(), storedVersion == 1);
            std::istream stream(&source);
            root.reset(CompressedStreamTools::readCompound(stream));
            if (source.failed())
                throw std::runtime_error("chunk data does not inflate");
        }
        std::vector<byte_t>().swap(readScratch);
        return loadChunkFromCompound(world, x, z, root.get(), status);
#else
        if (!region->getChunkData(x & 31, z & 31, readScratch, &readStatus))
        {
            if (status != nullptr && readStatus != RegionFile::ReadStatus::Missing)
                *status = ChunkLoadStatus::ReadError;
            return nullptr;
        }

        VectorInputStream stream(readScratch);
        std::unique_ptr<NBTTagCompound> root;
        {
            PlatformLoadWorkScope nbtWork(PlatformLoadWork::Nbt);
            root.reset(CompressedStreamTools::readCompound(stream));
        }
        return loadChunkFromCompound(world, x, z, root.get(), status);
#endif
    }
    catch (const std::exception &e)
    {
        MC_LOG_ERROR("chunk", "Invalid Anvil chunk %d,%d: %s\n", x, z, e.what());
        if (status != nullptr)
            *status = ChunkLoadStatus::ReadError;
        return nullptr;
    }
    catch (...)
    {
        MC_LOG_ERROR("chunk", "Invalid Anvil chunk %d,%d\n", x, z);
        if (status != nullptr)
            *status = ChunkLoadStatus::ReadError;
        return nullptr;
    }
}

bool AnvilChunkLoader::isChunkSaved(int_t x, int_t z)
{
    {
        std::lock_guard<std::mutex> guard(pendingMutex);
        if (pendingCoordinates.find(ChunkCoordIntPair(x, z)) != pendingCoordinates.end())
            return true;
    }
    if (storageDisabled)
        return false;

    // Same acquisition as loadChunk(), so this reads the header of the
    // RegionFile the writer updates rather than a second, stale instance.
    std::shared_ptr<RegionFile> region = RegionFileCache::acquireRegionFile(
        worldDir, x, z, RegionFileCache::Format::Anvil, readOnly);
    return region != nullptr && region->hasChunk(x & 31, z & 31);
}

Chunk *AnvilChunkLoader::loadChunkFromCompound(World *world, int_t expectedX, int_t expectedZ,
                                                NBTTagCompound *root, ChunkLoadStatus *status)
{
    PlatformLoadWorkScope decodeWork(PlatformLoadWork::ChunkDecode);
    if (root == nullptr || !root->hasKey("Level"))
        return nullptr;

    NBTTagCompound *level = root->getCompoundTag("Level");
    if (level == nullptr || !level->hasKey("Sections"))
        return nullptr;

    if (readOnly)
    {
        const int_t storedX = level->getInteger("xPos");
        const int_t storedZ = level->getInteger("zPos");
        if (storedX != expectedX || storedZ != expectedZ)
        {
            MC_LOG_WARN("chunk", "Anvil chunk %d,%d belongs to %d,%d; relocating chunk coordinates\n",
                        expectedX, expectedZ, storedX, storedZ);
            level->setInteger("xPos", expectedX);
            level->setInteger("zPos", expectedZ);
        }
    }

    Chunk *chunk = readChunkFromLevel(world, level);
    if (chunk == nullptr)
        return nullptr;

    if (!readOnly && !chunk->isAtLocation(expectedX, expectedZ))
    {
        MC_LOG_WARN("chunk", "Anvil chunk %d,%d belongs to %d,%d; relocating chunk coordinates\n",
                    expectedX, expectedZ, chunk->xPosition, chunk->zPosition);
        level->setInteger("xPos", expectedX);
        level->setInteger("zPos", expectedZ);
        delete chunk;
#if PLATFORM_DSI
        // The section arrays were moved out of the tag tree on the first
        // read, so there is nothing left to rebuild this chunk from; report
        // it unreadable and let it be generated again.
        chunk = nullptr;
#else
        chunk = readChunkFromLevel(world, level);
#endif
        if (chunk == nullptr)
        {
            if (status != nullptr)
                *status = ChunkLoadStatus::ReadError;
            return nullptr;
        }
    }

    chunk->removeUnknownBlocks();
    if (status != nullptr)
        *status = ChunkLoadStatus::Loaded;
    return chunk;
}

#if PLATFORM_DSI
namespace
{
// Deflates whatever is written to it, a kilobyte at a time, into `out`: the
// uncompressed NBT never exists as a whole.
class DeflateSink : public std::streambuf
{
public:
    explicit DeflateSink(std::vector<byte_t> &out) : out(out)
    {
#if PLATFORM_FAST_REGION_COMPRESSION
        const int level = Z_BEST_SPEED;
#else
        const int level = Z_DEFAULT_COMPRESSION;
#endif
        // Same stream RegionFile::write() produces (see its comment there).
        ok = deflateInit2(&zs, level, Z_DEFLATED, PLATFORM_DEFLATE_WINDOW_BITS,
                          PLATFORM_DEFLATE_MEM_LEVEL, Z_DEFAULT_STRATEGY) == Z_OK;
        initialized = ok;
    }
    ~DeflateSink() override
    {
        if (initialized)
            deflateEnd(&zs);
    }
    bool finish()
    {
        return pump(Z_FINISH);
    }
    bool good() const { return ok; }

protected:
    int_type overflow(int_type ch) override
    {
        if (traits_type::eq_int_type(ch, traits_type::eof()))
            return traits_type::not_eof(ch);
        pending[used++] = (unsigned char)ch;
        if (used == sizeof(pending) && !pump(Z_NO_FLUSH))
            return traits_type::eof();
        return ch;
    }
    std::streamsize xsputn(const char *src, std::streamsize count) override
    {
        std::streamsize done = 0;
        while (done < count)
        {
            const std::size_t room = sizeof(pending) - used;
            const std::size_t take = std::min<std::size_t>(room, (std::size_t)(count - done));
            std::memcpy(pending + used, src + done, take);
            used += take;
            done += (std::streamsize)take;
            if (used == sizeof(pending) && !pump(Z_NO_FLUSH))
                return done;
        }
        return count;
    }

private:
    bool pump(int flush)
    {
        if (!ok)
            return false;
        zs.next_in = pending;
        zs.avail_in = (uInt)used;
        for (;;)
        {
            // Grown in fixed steps: a doubling vector would briefly hold the
            // old and new copies of the whole compressed chunk.
            const std::size_t at = out.size();
            if (out.capacity() - at < 2048)
                out.reserve(out.capacity() + 8192);
            out.resize(out.capacity());
            zs.next_out = reinterpret_cast<Bytef *>(out.data() + at);
            zs.avail_out = (uInt)(out.size() - at);
            const int status = deflate(&zs, flush);
            out.resize(out.size() - zs.avail_out);
            if (status == Z_STREAM_END)
                break;
            if (status != Z_OK && status != Z_BUF_ERROR)
            {
                ok = false;
                return false;
            }
            if (flush != Z_FINISH && zs.avail_in == 0)
                break;
        }
        used = 0;
        return true;
    }

    std::vector<byte_t> &out;
    z_stream zs{};
    unsigned char pending[1024];
    std::size_t used = 0;
    bool ok = false;
    bool initialized = false;
};

void putByteArrayHeader(std::ostream &os, const char *name, std::size_t length)
{
    const std::size_t nameLength = std::strlen(name);
    const unsigned char head[3] = {7, 0, (unsigned char)nameLength}; // TAG_Byte_Array
    os.write(reinterpret_cast<const char *>(head), 3);
    os.write(name, (std::streamsize)nameLength);
    const unsigned char size[4] = {(unsigned char)(length >> 24), (unsigned char)(length >> 16),
                                   (unsigned char)(length >> 8), (unsigned char)length};
    os.write(reinterpret_cast<const char *>(size), 4);
}

void putByteArray(std::ostream &os, const char *name, const std::vector<byte_t> &bytes)
{
    putByteArrayHeader(os, name, bytes.size());
    if (!bytes.empty())
        os.write(reinterpret_cast<const char *>(bytes.data()), (std::streamsize)bytes.size());
}
}

// The DS save. saveChunk() below builds an NBT tree of the whole chunk (~82 KB
// of copied arrays), serializes that into a second buffer (~97 KB, reached by
// doubling), and RegionFile::write() then sizes a third for the compressed
// form: over 200 KB at once, more than a DS Lite has left while a world is
// loaded. Here the sections are written straight out of the chunk's own
// storage into a deflate stream, so the peak is zlib's state plus the
// compressed chunk, and the result is the same Anvil chunk byte for byte in
// content (tag order inside a compound is not significant).
//
// It is done in steps (slicedStep()) so that it can be spread over frames:
// compressing a whole chunk in one go is a stall of a tenth of a second and
// more.
struct AnvilChunkLoader::SlicedSave
{
    World *world = nullptr;
    Chunk *chunk = nullptr;
    // Everything in Level except Sections, as a compound of its own: tag 10,
    // empty name, the entries, TAG_End. Without its three header bytes that is
    // exactly how the Level compound has to end.
    std::vector<byte_t> rest;
    std::vector<byte_t> compressed;
    DeflateSink sink;
    std::ostream os;
    // The sections the list header promised, lowest first, and the one being
    // written. A chunk that stays loaded can change meanwhile: a promised
    // section that has gone is a failure (the save is done again whole), a new
    // one is left to the next save, which the change itself has asked for.
    std::uint32_t sections = 0;
    int section = 0;
    int part = 0; // of the section: 0 its blocks, 1 its nibble arrays
    bool finished = false;

    SlicedSave() : sink(compressed), os(&sink) {}
};

bool AnvilChunkLoader::beginSlicedSave(World *world, Chunk *chunk)
{
    if (sliced != nullptr || slicedDone != nullptr || world == nullptr || chunk == nullptr || storageDisabled || readOnly)
        return false;
    try
    {
        world->checkSessionLock();
        std::unique_ptr<SlicedSave> task(new SlicedSave());
        task->world = world;
        task->chunk = chunk;
        {
            std::unique_ptr<NBTTagCompound> level(new NBTTagCompound());
            writeChunkToLevel(chunk, world, level.get(), false);
            VectorOutputStream stream(task->rest);
            CompressedStreamTools::writeCompound(level.get(), stream);
        }
        if (task->rest.size() < 4 || task->rest[0] != 10 || task->rest[1] != 0 || task->rest[2] != 0)
            return false;
        task->compressed.reserve(16384);
        if (!task->sink.good())
            return false;

        static const unsigned char kOpen[] = {10, 0, 0, 10, 0, 5, 'L', 'e', 'v', 'e', 'l',
                                              9, 0, 8, 'S', 'e', 'c', 't', 'i', 'o', 'n', 's'};
        task->os.write(reinterpret_cast<const char *>(kOpen), sizeof(kOpen));

        ExtendedBlockStorage **storage = chunk->getBlockStorageArray();
        int_t count = 0;
        for (int_t i = 0; i < Chunk::SECTION_COUNT; ++i)
        {
            if (storage[i] != nullptr && storage[i]->func_48700_f() != 0)
            {
                task->sections |= 1u << i;
                ++count;
            }
        }
        // List header: element type (compound; byte for an empty list, as
        // NBTTagList writes it) and the element count.
        const unsigned char listHead[5] = {(unsigned char)(count > 0 ? 10 : 1), (unsigned char)(count >> 24),
                                           (unsigned char)(count >> 16), (unsigned char)(count >> 8), (unsigned char)count};
        task->os.write(reinterpret_cast<const char *>(listHead), 5);
        sliced = task.release();
        return true;
    }
    catch (...)
    {
        return false;
    }
}

int AnvilChunkLoader::slicedStep()
{
    SlicedSave &task = *sliced;
    std::ostream &os = task.os;
    while (task.section < Chunk::SECTION_COUNT && !(task.sections & (1u << task.section)))
        ++task.section;
    if (task.section < Chunk::SECTION_COUNT)
    {
        ExtendedBlockStorage *section = task.chunk->getBlockStorageArray()[task.section];
        if (section == nullptr)
            return -1;
        if (task.part == 0)
        {
            const unsigned char y[4] = {1, 0, 1, 'Y'}; // TAG_Byte "Y"
            os.write(reinterpret_cast<const char *>(y), 4);
            os.put((char)(section->getYLocation() >> 4));
            putByteArray(os, "Blocks", section->blockBytes());
            task.part = 1;
        }
        else
        {
            if (const NibbleArray *add = section->getBlockMSBArray())
                putByteArray(os, "Add", add->copyBytes());
            putByteArray(os, "Data", section->func_48697_j().copyBytes());
            putByteArray(os, "SkyLight", section->getSkylightArray().copyBytes());
            putByteArray(os, "BlockLight", section->getBlocklightArray().copyBytes());
            os.put((char)0); // end of this section's compound
            task.part = 0;
            ++task.section;
        }
        return os.good() ? 0 : -1;
    }

    os.write(reinterpret_cast<const char *>(task.rest.data() + 3), (std::streamsize)(task.rest.size() - 3));
    os.put((char)0); // end of the root compound
    std::vector<byte_t>().swap(task.rest);
    if (!os.good() || !task.sink.finish() || task.compressed.empty())
        return -1;

    std::shared_ptr<RegionFile> region = RegionFileCache::acquireRegionFile(
        worldDir, task.chunk->xPosition, task.chunk->zPosition, RegionFileCache::Format::Anvil);
    region->writeAlreadyCompressed(task.chunk->xPosition & 31, task.chunk->zPosition & 31,
                                   task.compressed.data(), task.compressed.size());
    return 1;
}

bool AnvilChunkLoader::continueSlicedSave(long_t budgetUs)
{
    if (slicedDone != nullptr)
        return true;
    if (sliced == nullptr)
        return false;
    const long_t startNs = System::nanoTime();
    int result = 0;
    try
    {
        do
            result = slicedStep();
        while (result == 0 && (budgetUs <= 0 || (System::nanoTime() - startNs) / 1000 < budgetUs));
    }
    catch (...)
    {
        result = -1;
    }
    if (result == 0)
        return false;

    World *world = sliced->world;
    Chunk *chunk = sliced->chunk;
    delete sliced;
    sliced = nullptr;
    if (result < 0)
    {
        // Nothing has reached the region file. Once more, in one go, from the
        // chunk as it is now.
        bool ok = false;
        try
        {
            ok = saveChunkStreaming(world, chunk);
        }
        catch (...)
        {
        }
        if (!ok)
            MC_LOG_ERROR("chunk", "Could not save Anvil chunk %d,%d\n", chunk->xPosition, chunk->zPosition);
    }
    slicedDone = chunk;
    return true;
}

bool AnvilChunkLoader::hasSlicedSaveTask() const
{
    return sliced != nullptr || slicedDone != nullptr;
}

Chunk *AnvilChunkLoader::slicedSaveChunk() const
{
    return sliced != nullptr ? sliced->chunk : slicedDone;
}

void AnvilChunkLoader::cancelSlicedSave()
{
    delete sliced;
    sliced = nullptr;
    slicedDone = nullptr;
}

void AnvilChunkLoader::finishSlicedSaveNow()
{
    if (sliced != nullptr)
        continueSlicedSave(0);
}

Chunk *AnvilChunkLoader::takeSlicedSaveChunk()
{
    Chunk *chunk = slicedDone;
    slicedDone = nullptr;
    return chunk;
}

// The same save in one go, beside whatever sliced one is under way.
bool AnvilChunkLoader::saveChunkStreaming(World *world, Chunk *chunk)
{
    SlicedSave *const outer = sliced;
    Chunk *const outerDone = slicedDone;
    sliced = nullptr;
    slicedDone = nullptr;
    bool ok = false;
    if (beginSlicedSave(world, chunk))
    {
        int result = 0;
        try
        {
            do
                result = slicedStep();
            while (result == 0);
        }
        catch (...)
        {
            result = -1;
        }
        ok = result > 0;
        delete sliced;
    }
    sliced = outer;
    slicedDone = outerDone;
    return ok;
}
#endif

void AnvilChunkLoader::saveChunk(World *world, Chunk *chunk)
{
    if (world == nullptr || chunk == nullptr || storageDisabled || readOnly)
        return;

    world->checkSessionLock();

#if PLATFORM_DSI
    // No falling back to the path below: it needs several times the memory,
    // so where this one could not get its ~50 KB that one cannot succeed.
    try
    {
        if (!saveChunkStreaming(world, chunk))
            MC_LOG_ERROR("chunk", "Could not save Anvil chunk %d,%d\n", chunk->xPosition, chunk->zPosition);
    }
    catch (...)
    {
        MC_LOG_ERROR("chunk", "Could not save Anvil chunk %d,%d (exception)\n", chunk->xPosition, chunk->zPosition);
    }
    return;
#endif

    try
    {
        std::unique_ptr<NBTTagCompound> root(new NBTTagCompound());
        NBTTagCompound *level = new NBTTagCompound();
        root->setTag("Level", level);
        writeChunkToLevel(chunk, world, level);

        std::vector<byte_t> serialized;
#ifdef PS2_PLATFORM
        serialized.reserve(64 * 1024);
#endif
        VectorOutputStream stream(serialized);
        CompressedStreamTools::writeCompound(root.get(), stream);
        if (!stream.good())
            throw std::runtime_error("Failed to serialize Anvil chunk");

        // Drop the NBT object graph before the save waits in the worker queue.
        // A queued chunk now owns one contiguous byte vector instead of dozens
        // of separately allocated tag/list/array objects, which matters on the
        // PS2's fragmentation-sensitive heap while terrain is streaming.
        root.reset();
        queueChunkToSave(ChunkCoordIntPair(chunk->xPosition, chunk->zPosition), std::move(serialized));
    }
    catch (const std::exception &e)
    {
        MC_LOG_ERROR("chunk", "Failed to queue Anvil chunk %d,%d: %s\n",
                     chunk->xPosition, chunk->zPosition, e.what());
    }
    catch (...)
    {
        MC_LOG_ERROR("chunk", "Failed to queue Anvil chunk %d,%d: unknown exception\n",
                     chunk->xPosition, chunk->zPosition);
    }
}

void AnvilChunkLoader::writeChunkToLevel(Chunk *chunk, World *world, NBTTagCompound *level, bool withSections)
{
    level->setInteger("xPos", chunk->xPosition);
    level->setInteger("zPos", chunk->zPosition);
    level->setLong("LastUpdate", world->getWorldTime());
    level->setIntArray("HeightMap", std::vector<int_t>(chunk->heightMap, chunk->heightMap + 256));
    level->setBoolean("TerrainPopulated", chunk->isTerrainPopulated);

    if (withSections)
    {
    NBTTagList *sections = new NBTTagList();
    ExtendedBlockStorage **storage = chunk->getBlockStorageArray();
    for (int_t sectionIndex = 0; sectionIndex < Chunk::SECTION_COUNT; ++sectionIndex)
    {
        ExtendedBlockStorage *section = storage[sectionIndex];
        if (section == nullptr || section->func_48700_f() == 0)
            continue;

        NBTTagCompound *tag = new NBTTagCompound();
        tag->setByte("Y", (byte_t)(section->getYLocation() >> 4));
        tag->setByteArray("Blocks", section->blockBytes());
        if (const NibbleArray *add = section->getBlockMSBArray())
            tag->setByteArray("Add", add->copyBytes());
        tag->setByteArray("Data", section->func_48697_j().copyBytes());
        tag->setByteArray("SkyLight", section->getSkylightArray().copyBytes());
        tag->setByteArray("BlockLight", section->getBlocklightArray().copyBytes());
        sections->appendTag(tag);
    }
    level->setTag("Sections", sections);
    }
    level->setByteArray("Biomes", chunk->getBiomeArray());

    chunk->hasEntities = false;
    NBTTagList *entitiesTag = new NBTTagList();
    for (int_t sectionIndex = 0; sectionIndex < Chunk::SECTION_COUNT; ++sectionIndex)
    {
        for (Entity *entity : chunk->entities[sectionIndex])
        {
            if (entity == nullptr)
                continue;

            // Chunk entity buckets are non-owning indexes. Java's GC made a stale
            // reference survivable; in C++ it is a use-after-free as soon as the
            // save path calls a virtual method on it. Validate the raw address
            // against World's authoritative live list before dereferencing it.
            if (!world->isLoadedEntityPointer(entity))
            {
                MC_LOG_ERROR("chunk",
                    "Skipping stale entity pointer while saving chunk %d,%d section=%d ptr=%p\n",
                    chunk->xPosition, chunk->zPosition, sectionIndex, (void *)entity);
                continue;
            }

            // A live entity indexed in the wrong chunk/section is also evidence
            // of a stale duplicate. Serialize only the authoritative bucket.
            if (!entity->addedToChunk || entity->chunkCoordX != chunk->xPosition ||
                entity->chunkCoordZ != chunk->zPosition || entity->chunkCoordY != sectionIndex)
            {
                MC_LOG_WARN("chunk",
                    "Skipping misindexed entity id=%d saveChunk=%d,%d/%d entityChunk=%d,%d/%d added=%d\n",
                    entity->entityId, chunk->xPosition, chunk->zPosition, sectionIndex,
                    entity->chunkCoordX, entity->chunkCoordZ, entity->chunkCoordY,
                    entity->addedToChunk ? 1 : 0);
                continue;
            }

            chunk->hasEntities = true;
            NBTTagCompound *entityTag = new NBTTagCompound();
            if (entity->addEntityID(entityTag))
                entitiesTag->appendTag(entityTag);
            else
                delete entityTag;
        }
    }
    level->setTag("Entities", entitiesTag);

    NBTTagList *tileEntitiesTag = new NBTTagList();
    for (const ChunkPosition &position : chunk->chunkTileEntityOrder.valuesInIterationOrder())
    {
        auto it = chunk->chunkTileEntityMap.find(position);
        if (it == chunk->chunkTileEntityMap.end() || it->second == nullptr)
            continue;
        TileEntity *tileEntity = it->second;
        if (!world->isLoadedTileEntityPointer(tileEntity))
        {
            MC_LOG_ERROR("chunk",
                "Skipping stale tile entity pointer while saving chunk %d,%d ptr=%p\n",
                chunk->xPosition, chunk->zPosition, (void *)tileEntity);
            continue;
        }
        if (JavaArithmetic::intShr(tileEntity->xCoord, 4) != chunk->xPosition ||
            JavaArithmetic::intShr(tileEntity->zCoord, 4) != chunk->zPosition ||
            tileEntity->yCoord < 0 || tileEntity->yCoord >= WorldHeight::HEIGHT)
        {
            MC_LOG_WARN("chunk",
                "Skipping misindexed tile entity saveChunk=%d,%d tile=%d,%d,%d ptr=%p\n",
                chunk->xPosition, chunk->zPosition, tileEntity->xCoord, tileEntity->yCoord,
                tileEntity->zCoord, (void *)tileEntity);
            continue;
        }
        NBTTagCompound *tileTag = new NBTTagCompound();
        tileEntity->writeToNBT(tileTag);
        tileEntitiesTag->appendTag(tileTag);
    }
    level->setTag("TileEntities", tileEntitiesTag);

    std::vector<NextTickListEntry *> pending = world->getPendingBlockUpdates(chunk, false);
    if (!pending.empty())
    {
        const long_t now = world->getWorldTime();
        NBTTagList *ticks = new NBTTagList();
        for (NextTickListEntry *entry : pending)
        {
            if (entry == nullptr)
                continue;
#if PLATFORM_DSI
            // As plain numbers, not tags: see NBTTagList::packedTileTicks.
            const std::int32_t packed[5] = {entry->xCoord, entry->yCoord, entry->zCoord, entry->blockID,
                JavaArithmetic::longToInt(JavaArithmetic::longSub(entry->scheduledTime, now))};
            ticks->packedTileTicks.insert(ticks->packedTileTicks.end(), packed, packed + 5);
            continue;
#endif
            NBTTagCompound *tick = new NBTTagCompound();
            tick->setInteger("i", entry->blockID);
            tick->setInteger("x", entry->xCoord);
            tick->setInteger("y", entry->yCoord);
            tick->setInteger("z", entry->zCoord);
            tick->setInteger("t", JavaArithmetic::longToInt(JavaArithmetic::longSub(entry->scheduledTime, now)));
            ticks->appendTag(tick);
        }
        level->setTag("TileTicks", ticks);
    }
}

Chunk *AnvilChunkLoader::readChunkFromLevel(World *world, NBTTagCompound *level)
{
#if PLATFORM_PS2 && MC_LOG_LEVEL > 2
    const std::uint32_t blocksStart = platformProfileRenderPhaseBegin();
#endif
    const int_t x = level->getInteger("xPos");
    const int_t z = level->getInteger("zPos");
    std::unique_ptr<Chunk> chunk(new Chunk(world, x, z));
    chunk->isTerrainPopulated = level->getBoolean("TerrainPopulated");

    std::vector<int_t> heightMap = level->getIntArray("HeightMap");
    if (heightMap.size() == 256)
        std::copy(heightMap.begin(), heightMap.end(), chunk->heightMap);

    NBTTagList *sections = level->getTagList("Sections");
    ExtendedBlockStorage **storage = chunk->getBlockStorageArray();
    for (int_t index = 0; index < sections->tagCount(); ++index)
    {
        NBTTagCompound *tag = dynamic_cast<NBTTagCompound *>(sections->tagAt(index));
        if (tag == nullptr)
            continue;

        const int_t sectionY = ((int_t)tag->getByte("Y")) & 0xff;
        if (sectionY < 0 || sectionY >= Chunk::SECTION_COUNT)
            continue;

        auto readSectionArray = [this, tag](const jstring &name)
        {
#if PLATFORM_DSI
            // Always move: the tag tree is thrown away right after this, and a
            // copy would hold every section of the chunk twice.
            (void)this;
            return tag->takeByteArray(name);
#else
            return readOnly ? tag->takeByteArray(name) : tag->getByteArray(name);
#endif
        };

        std::vector<byte_t> blocks = readSectionArray("Blocks");
        std::unique_ptr<NibbleArray> add;
        if (tag->hasKey("Add"))
            add.reset(new NibbleArray(readSectionArray("Add"), 4));

        NibbleArray metadata(readSectionArray("Data"), 4);
        NibbleArray blockLight(readSectionArray("BlockLight"), 4);
        NibbleArray skyLight(readSectionArray("SkyLight"), 4);

        std::unique_ptr<ExtendedBlockStorage> section(new ExtendedBlockStorage(
            sectionY << 4, std::move(blocks), std::move(add), std::move(metadata),
            std::move(blockLight), std::move(skyLight)));
        section->func_48708_d();

        const bool hasSky = world == nullptr || world->worldProvider == nullptr || !world->worldProvider->hasNoSky;
        if (readOnly && ChunkMemoryPolicy::canDiscardEmptyAnvilSection(
                section->func_48700_f(), hasSky,
                section->getBlocklightArray().copyBytes(), section->getSkylightArray().copyBytes()))
        {
            delete storage[sectionY];
            storage[sectionY] = nullptr;
            continue;
        }

        delete storage[sectionY];
        storage[sectionY] = section.release();
    }

    if (level->hasKey("Biomes"))
        chunk->setBiomeArray(level->getByteArray("Biomes"));
#if PLATFORM_PS2 && MC_LOG_LEVEL > 2
    platformProfileChunkDecode(blocksStart, PlatformChunkDecodeStage::Blocks);
#endif

    if (heightMap.size() != 256)
    {
#if PLATFORM_PS2 && MC_LOG_LEVEL > 2
        const std::uint32_t lightingStart = platformProfileRenderPhaseBegin();
#endif
        chunk->generateSkylightMap();
#if PLATFORM_PS2 && MC_LOG_LEVEL > 2
        platformProfileChunkDecode(lightingStart, PlatformChunkDecodeStage::Lighting);
#endif
    }

#if PLATFORM_PS2 && MC_LOG_LEVEL > 2
    const std::uint32_t entityDecodeStart = platformProfileRenderPhaseBegin();
#endif
    if (level->hasKey("Entities"))
    {
        NBTTagList *entities = level->getTagList("Entities");
        for (int_t index = 0; index < entities->tagCount(); ++index)
        {
            NBTTagCompound *tag = dynamic_cast<NBTTagCompound *>(entities->tagAt(index));
            if (tag == nullptr)
                continue;
            Entity *entity = EntityList::createEntityFromNBT(tag, world);
            if (entity == nullptr)
                continue;

            chunk->addEntity(entity);
            chunk->hasEntities = true;
        }
    }
#if PLATFORM_PS2 && MC_LOG_LEVEL > 2
    platformProfileChunkDecode(entityDecodeStart, PlatformChunkDecodeStage::Entities);
    const std::uint32_t tileEntityDecodeStart = platformProfileRenderPhaseBegin();
#endif

    if (level->hasKey("TileEntities"))
    {
        NBTTagList *tileEntities = level->getTagList("TileEntities");
        for (int_t index = 0; index < tileEntities->tagCount(); ++index)
        {
            NBTTagCompound *tag = dynamic_cast<NBTTagCompound *>(tileEntities->tagAt(index));
            if (tag == nullptr)
                continue;
            TileEntity *tile = TileEntity::createAndLoadEntity(tag);
            if (tile != nullptr)
                chunk->addTileEntity(tile);
        }
    }
#if PLATFORM_PS2 && MC_LOG_LEVEL > 2
    platformProfileChunkDecode(tileEntityDecodeStart, PlatformChunkDecodeStage::TileEntities);
    const std::uint32_t tileTickDecodeStart = platformProfileRenderPhaseBegin();
#endif

    if (level->hasKey("TileTicks"))
    {
        NBTTagList *ticks = level->getTagList("TileTicks");
#if PLATFORM_DSI
        // Read as plain numbers, not tags: see NBTTagList::packedTileTicks.
        for (std::size_t at = 0; at + 5 <= ticks->packedTileTicks.size(); at += 5)
        {
            const std::int32_t *tick = ticks->packedTileTicks.data() + at;
            world->scheduleBlockUpdateFromLoad(tick[0], tick[1], tick[2], tick[3], tick[4]);
        }
#endif
        for (int_t index = 0; index < ticks->tagCount(); ++index)
        {
            NBTTagCompound *tag = dynamic_cast<NBTTagCompound *>(ticks->tagAt(index));
            if (tag == nullptr)
                continue;
            world->scheduleBlockUpdateFromLoad(
                tag->getInteger("x"), tag->getInteger("y"), tag->getInteger("z"),
                tag->getInteger("i"), tag->getInteger("t"));
        }
    }
#if PLATFORM_PS2 && MC_LOG_LEVEL > 2
    platformProfileChunkDecode(tileTickDecodeStart, PlatformChunkDecodeStage::TileTicks);
#endif

    return chunk.release();
}

void AnvilChunkLoader::saveExtraChunkData(World *world, Chunk *chunk)
{
    (void)world;
    (void)chunk;
}

void AnvilChunkLoader::addRandomArmor()
{
    chunkTick();
}

void AnvilChunkLoader::chunkTick()
{
}

bool AnvilChunkLoader::copyPendingChunkData(const ChunkCoordIntPair &position, std::vector<byte_t> &out)
{
    std::lock_guard<std::mutex> guard(pendingMutex);
    if (pendingCoordinates.find(position) == pendingCoordinates.end())
        return false;

    for (AnvilChunkLoaderPending *pending : pendingSaves)
    {
        if (pending != nullptr && pending->chunkPosition == position && !pending->serializedData.empty())
        {
            out = pending->serializedData;
            return true;
        }
    }
    return false;
}

void AnvilChunkLoader::queueChunkToSave(const ChunkCoordIntPair &position, std::vector<byte_t> serialized)
{
    if (serialized.empty() || storageDisabled || readOnly)
        return;

    bool queueWorker = false;
    {
        std::lock_guard<std::mutex> guard(pendingMutex);
        if (pendingCoordinates.find(position) != pendingCoordinates.end())
        {
            for (AnvilChunkLoaderPending *pending : pendingSaves)
            {
                if (pending != nullptr && pending->chunkPosition == position)
                {
                    if (pending->serializedData.capacity() >= serialized.size())
                    {
                        pending->serializedData.assign(serialized.begin(), serialized.end());
                    }
                    else
                    {
                        pending->serializedData.swap(serialized);
                    }
                    return;
                }
            }
        }

        pendingSaves.push_back(new AnvilChunkLoaderPending(position, std::move(serialized)));
        pendingCoordinates.insert(position);
        queueWorker = true;
    }

    if (queueWorker)
        ThreadedFileIOBase::threadedIOInstance.queueIO(this);
}

void AnvilChunkLoader::writePendingChunk(AnvilChunkLoaderPending *pending)
{
    if (pending == nullptr || pending->serializedData.empty() || storageDisabled || readOnly)
        return;

    std::shared_ptr<RegionFile> region = RegionFileCache::acquireRegionFile(
        worldDir, pending->chunkPosition.chunkXPos, pending->chunkPosition.chunkZPos,
        RegionFileCache::Format::Anvil);
    region->write(pending->chunkPosition.chunkXPos & 31, pending->chunkPosition.chunkZPos & 31,
                  pending->serializedData.data(), (int_t)pending->serializedData.size());
}

bool AnvilChunkLoader::writeNextIO()
{
    AnvilChunkLoaderPending *pending = nullptr;
    {
        std::lock_guard<std::mutex> guard(pendingMutex);
        if (pendingSaves.empty())
            return false;
        pending = pendingSaves.front();
        pendingSaves.erase(pendingSaves.begin());
        if (pending != nullptr)
            pendingCoordinates.erase(pending->chunkPosition);
    }

    std::unique_ptr<AnvilChunkLoaderPending> ownedPending(pending);
    try
    {
        writePendingChunk(pending);
    }
    catch (const std::exception &e)
    {
        if (pending != nullptr)
        {
            MC_LOG_ERROR("chunk", "Failed to save queued Anvil chunk %d,%d: %s\n",
                         pending->chunkPosition.chunkXPos, pending->chunkPosition.chunkZPos, e.what());
        }
        else
        {
            MC_LOG_ERROR("chunk", "Failed to save queued Anvil chunk: %s\n", e.what());
        }
    }
    return true;
}

void AnvilChunkLoader::saveExtraData()
{
    ThreadedFileIOBase::threadedIOInstance.waitForFinish();
    RegionFileCache::clearCache();
}

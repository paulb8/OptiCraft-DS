#pragma once

// Overrides that exist only because the target is a DS / DS Lite: 4 MB of main
// RAM in total, of which the program itself takes ~2.7 MB, leaving ~1.2 MB of
// heap. The DSi tuning files before this one were sized against 16 MB.
//
// Included last from DsiTuning.h so everything here wins. Every number in this
// file should say what it costs in bytes, because bytes are the whole point.

#if PLATFORM_DSI

// The same ROM on a DSi, started in DSi mode, finds 16 MB and a heap of some
// 13 MB (DsiEarlyMemory.cpp). The limits below that are there for want of
// memory are lifted then: dsiBigRam() is true, and a limit that says
// "dsiBigRam() ? a : b" is b on a DS or DS Lite. What a DSi does not have more
// of is video memory and polygons per frame, so what is drawn stays the same.
#ifdef __cplusplus
bool dsiBigRam();
#endif

// Shared immediate-mode vertex scratch: 8 ints (32 bytes) per vertex. The
// inherited PS2 value was 0x10000 ints = 256 KB, allocated before main(). The
// DS GPU cannot draw more than 6144 vertices in a frame in the first place.
// 0x2000 ints = 32 KB = 1024 vertices; the buffer still doubles on demand.
#undef  PLATFORM_TESSELLATOR_BUFFER_INTS
#define PLATFORM_TESSELLATOR_BUFFER_INTS 0x2000

// Pending light jobs, 28 bytes each. The inherited PS2 cap (6144) lets the
// queue reach 172 KB, and it gets there by doubling: generating the chunks
// ahead of a walking player grew it 28 KB -> 57 KB, and that second step was
// the allocation that failed. 1024 jobs = 28 KB. A full queue drops the job;
// the block changes around it schedule it again as the backlog drains.
#undef  PLATFORM_LIGHTING_QUEUE_HARD_CAP
#define PLATFORM_LIGHTING_QUEUE_HARD_CAP (dsiBigRam() ? 6144 : 1024)

// Unload a column as soon as it leaves the 3x3 the player needs. The inherited
// one-ring hysteresis kept the columns behind a walking player resident: 12
// columns instead of 9, each ~32 KB of blocks plus ~50 KB of chunk meshes,
// which is more than the heap has spare. The cost is that pacing across a
// chunk border saves and reloads a column; PLATFORM_MIN_UNUSED_TICKS_BEFORE_
// UNLOAD still delays that by 1.5 s.
#undef  PLATFORM_CHUNK_UNLOAD_RADIUS
#define PLATFORM_CHUNK_UNLOAD_RADIUS (dsiBigRam() ? 2 : 1)
#undef  PLATFORM_READ_ONLY_CHUNK_UNLOAD_RADIUS
#define PLATFORM_READ_ONLY_CHUNK_UNLOAD_RADIUS PLATFORM_CHUNK_UNLOAD_RADIUS

// No per-block / per-item statistics (StatList.cpp): the Statistics screen's
// Blocks and Items tabs stay empty; General and the achievements still work.
#undef  PLATFORM_PER_ITEM_STATS
#define PLATFORM_PER_ITEM_STATS 0

// Section meshes being built at once. Each holds a half-built mesh (20-40 KB),
// and the scheduler used to start as many as it had time for. One streaming
// build at a time, plus one slot kept back so a block edit never waits for it.
#undef  PLATFORM_MESH_STAGING_SLOTS
#define PLATFORM_MESH_STAGING_SLOTS 2
#undef  PLATFORM_MESH_STAGING_RESERVE_FOR_URGENT
#define PLATFORM_MESH_STAGING_RESERVE_FOR_URGENT 1
#undef  PLATFORM_MESH_STAGING_ALWAYS_RESERVE
#define PLATFORM_MESH_STAGING_ALWAYS_RESERVE 1

// Nether portal animation frames (Minecraft.cpp): 33 KB from boot.
#undef  PLATFORM_PORTAL_TEXTURE_FX
#define PLATFORM_PORTAL_TEXTURE_FX 0

// Path search size. The node table is sized from this once per Pathfinder
// (12 bytes a slot): 24 KB at the inherited value, 6 KB at 48. Mobs give up on
// long or twisting routes sooner.
#undef  PLATFORM_PATHFIND_MAX_NODES
#define PLATFORM_PATHFIND_MAX_NODES (dsiBigRam() ? 192 : 48)

// Free heap below which no further chunk column is loaded while columns the
// player has left are still waiting to be saved and freed (ChunkProvider.cpp,
// provideChunk()). One column: ~55 KB resident, about as much again in chunk
// meshes, ~100 KB in passing while its save is read.
#undef  PLATFORM_DSI_CHUNK_LOAD_HEADROOM_BYTES
#define PLATFORM_DSI_CHUNK_LOAD_HEADROOM_BYTES (300 * 1024)

// Heap that chunk section meshes may hold between them
// (RenderGlobalDsi.cpp). A section is 48-60 bytes a quad: about 20 KB over
// plain ground, 40-50 KB in forest or over water, and eighteen are in range.
// Everything else in a loaded world comes to about 1.05 MB of the 1.8 MB
// heap, and loading a chunk column wants 300 KB clear.
#undef  PLATFORM_DSI_MESH_BUDGET_BYTES
#define PLATFORM_DSI_MESH_BUDGET_BYTES (dsiBigRam() ? 2400 * 1024 : 300 * 1024)
// The pages those meshes are kept in (DsiMeshPagePool.h), 1 KB each, reserved
// in .bss: the budget above plus room for the section being built.
#undef  PLATFORM_DSI_MESH_POOL_PAGES
#define PLATFORM_DSI_MESH_POOL_PAGES 400
// With big RAM the pool is taken from the heap instead, this many pages.
#define PLATFORM_DSI_MESH_POOL_PAGES_BIG 2800
// Room one more section is assumed to need, when deciding whether to start it.
#undef  PLATFORM_DSI_MESH_SECTION_ESTIMATE_BYTES
#define PLATFORM_DSI_MESH_SECTION_ESTIMATE_BYTES (48 * 1024)

#endif // PLATFORM_DSI

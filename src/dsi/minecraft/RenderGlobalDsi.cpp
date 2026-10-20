// A byte budget for chunk section meshes on the DS.
//
// A section's mesh is the single largest thing a loaded world keeps on the
// heap, and its size follows the terrain: a forest or a lake costs twice what
// open ground does. With all eighteen sections in range meshed, a snowy forest
// held more than the heap had and the game ran out of memory within a minute
// of standing there. The GPU draws 2048 polygons a frame in any case, a
// fraction of what those meshes contain.
//
// So the meshes are held to PLATFORM_DSI_MESH_BUDGET_BYTES. Over it, sections
// outside the view give theirs up, farthest first, and are meshed again when
// the player turns towards them. Near it, nothing new is started outside the
// view, and at it nothing new is started at all except right around the
// player, so in terrain too heavy to mesh whole the far sections in view stay
// empty rather than the game stopping.
#ifdef DSI_PLATFORM

#include "net/minecraft/src/RenderGlobal.h"

#include "client/Minecraft.h"
#include "net/minecraft/src/EntityLiving.h"
#include "net/minecraft/src/WorldRenderer.h"
#include "net/minecraft/src/AxisAlignedBB.h"
#include "net/minecraft/src/MathHelper.h"
#include "platform/Log.h"
#include "platform/PlatformTuning.h"

// The sections the player is standing in and on (the same test as isHome in
// RenderGlobal::updateRenderers). These never give their mesh up: the
// scheduler builds them again at once, budget or not, and on hardware the two
// went round in a circle, 40 ms of meshing a frame for as long as the player
// stood there looking the other way.
static bool dsiIsPlayersSection(const WorldRenderer *renderer, const EntityLiving *viewer)
{
	const int_t x = MathHelper::floor_double(viewer->posX);
	const int_t y = MathHelper::floor_double(viewer->boundingBox->minY);
	const int_t z = MathHelper::floor_double(viewer->posZ);
	return x >= renderer->posX && x < renderer->posX + 16 && z >= renderer->posZ && z < renderer->posZ + 16 &&
		y + 2 >= renderer->posY && y - 2 < renderer->posY + 16;
}

// Brings the meshes back under the budget. True if any were given up.
bool RenderGlobal::trimDsiMeshCache(EntityLiving *viewer)
{
	dsiMeshBytes = 0;
	if (worldRenderers == nullptr || viewer == nullptr)
		return false;

	static unsigned dsiNeighbourCheckFrame = 0;
	++dsiNeighbourCheckFrame;
	const int_t total = renderChunksWide * renderChunksTall * renderChunksDeep;
	for (int_t i = 0; i < total; ++i)
	{
		if (worldRenderers[i] == nullptr)
			continue;
		dsiMeshBytes += worldRenderers[i]->dsiPublishedMeshBytes();
		// A section meshed in a hurry beside a column that was not loaded yet
		// (WorldRenderer::dsiHurried) is done properly once it is.
		if (worldRenderers[i]->dsiNeighboursMissing && ((dsiNeighbourCheckFrame + i) & 15) == 0 &&
			worldRenderers[i]->dsiNeighboursComplete())
		{
			worldRenderers[i]->dsiNeighboursMissing = false;
			worldRenderers[i]->markDirty();
			enqueueRendererUpdate(worldRenderers[i]);
		}
		if (worldRenderers[i]->dsiRequeueAfterRelease)
		{
			worldRenderers[i]->dsiRequeueAfterRelease = false;
			enqueueRendererUpdate(worldRenderers[i]);
		}
	}

	bool released = false;
	while (dsiMeshBytes > PLATFORM_DSI_MESH_BUDGET_BYTES)
	{
		WorldRenderer *victim = nullptr;
		float farthest = 0.0f;
		for (int_t i = 0; i < total; ++i)
		{
			WorldRenderer *candidate = worldRenderers[i];
			if (candidate == nullptr || candidate->isInFrustum || candidate->isTerrainBuildInProgress() ||
				candidate->dsiPublishedMeshBytes() == 0 || dsiIsPlayersSection(candidate, viewer))
				continue;
			const float distance = candidate->distanceToEntitySquared(viewer);
			if (victim == nullptr || distance > farthest)
			{
				victim = candidate;
				farthest = distance;
			}
		}
		if (victim == nullptr)
			break; // everything left is in view
		const std::size_t freed = victim->dsiReleasePublishedMeshForBudget();
		if (freed == 0)
			break;
		dsiMeshBytes -= freed;
		enqueueRendererUpdate(victim);
		released = true;
		MC_LOG_INFO("mesh", "budget: section %d,%d,%d gave up %u KB, %u KB held\n", (int)victim->posX,
			(int)victim->posY, (int)victim->posZ, (unsigned)(freed / 1024u), (unsigned)(dsiMeshBytes / 1024u));
	}
	return released;
}

// The light is baked into the meshes, so when the lightmap changes they are
// made again: those the sun reaches when it is only the time of day, all of
// them otherwise (the brightness setting). A section keeps its old mesh on
// screen until the new one is done; a build under way starts over, or it would
// come out half in the old light.
void RenderGlobal::dsiLightmapChanged(bool daylightOnly)
{
	if (worldRenderers == nullptr)
		return;
	const int_t total = renderChunksWide * renderChunksTall * renderChunksDeep;
	for (int_t i = 0; i < total; ++i)
	{
		WorldRenderer *renderer = worldRenderers[i];
		if (renderer == nullptr)
			continue;
		const bool built = renderer->hasPublishedTerrain() && (!daylightOnly || renderer->isChunkLit);
		if (!built && !renderer->isTerrainBuildInProgress())
			continue;
		renderer->markDirty();
		enqueueRendererUpdate(renderer);
	}
}

// The pool ran out under a section being built: the farthest section out of
// view gives its mesh up at once, or failing that the farthest one in view,
// if it is farther off than the one being built. Whatever has to go missing
// is then in the distance. False when there is none to give.
bool RenderGlobal::dsiMeshPoolMakeRoom(WorldRenderer *builder)
{
	Minecraft *minecraft = Minecraft::getMinecraft();
	RenderGlobal *self = minecraft != nullptr ? minecraft->renderGlobal : nullptr;
	EntityLiving *viewer = minecraft != nullptr ? minecraft->renderViewEntity : nullptr;
	if (self == nullptr || viewer == nullptr || self->worldRenderers == nullptr)
		return false;

	const int_t total = self->renderChunksWide * self->renderChunksTall * self->renderChunksDeep;
	WorldRenderer *victim = nullptr;
	float farthest = 0.0f;
	for (int inView = 0; inView < 2 && victim == nullptr; ++inView)
	{
		// In view, only a section clearly farther than the builder itself.
		farthest = inView ? builder->distanceToEntitySquared(viewer) + 16.0f * 16.0f : 0.0f;
		for (int_t i = 0; i < total; ++i)
		{
			WorldRenderer *candidate = self->worldRenderers[i];
			if (candidate == nullptr || candidate == builder || candidate->isInFrustum != (inView != 0) ||
				candidate->isTerrainBuildInProgress() || candidate->dsiPublishedMeshBytes() == 0 ||
				dsiIsPlayersSection(candidate, viewer))
				continue;
			const float distance = candidate->distanceToEntitySquared(viewer);
			if (distance > farthest)
			{
				victim = candidate;
				farthest = distance;
			}
		}
	}
	if (victim == nullptr)
		return false;
	const std::size_t freed = victim->dsiReleasePublishedMeshForBudget();
	if (freed == 0)
		return false;
	// Called from inside a build step, with the update queue in use: the
	// victim is queued again by the next trimDsiMeshCache().
	victim->dsiRequeueAfterRelease = true;
	MC_LOG_INFO("mesh", "pool: section %d,%d,%d gave up %u KB for one being built\n", (int)victim->posX,
		(int)victim->posY, (int)victim->posZ, (unsigned)(freed / 1024u));
	return true;
}

// Whether the scheduler may start (or continue) meshing this section.
bool RenderGlobal::dsiMeshBudgetAllowsBuild(WorldRenderer *candidate, EntityLiving *viewer) const
{
	// A build under way is finished, and a section that already has a mesh is
	// only replacing it (a block changed).
	if (candidate->isTerrainBuildInProgress() || candidate->hasPublishedTerrain())
		return true;
	// A section that has been given up before is known to the byte. Going by
	// the estimate alone, a 120 KB section of a city was built into 50 KB of
	// room, given up again the moment it was done, and built again: four
	// seconds of meshing each time, for nothing, with sections in view waiting.
	const std::size_t needed = candidate->dsiLastMeshBytes != 0 ? candidate->dsiLastMeshBytes
		: (std::size_t)PLATFORM_DSI_MESH_SECTION_ESTIMATE_BYTES;
	if (dsiMeshBytes + needed <= PLATFORM_DSI_MESH_BUDGET_BYTES)
		return true;
	// No room for another. Out of view it waits: it would be the first to be
	// given up again. In view it is still built if it is right around the
	// player (within a section and a half of its centre), where a hole would
	// be the ground under their feet.
	if (!candidate->isInFrustum)
		return false;
	return candidate->distanceToEntitySquared(viewer) < 24.0f * 24.0f;
}

#endif // DSI_PLATFORM

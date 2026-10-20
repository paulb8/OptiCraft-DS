#include "VillageCollection.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>

#include "Block.h"
#include "BlockDoor.h"
#include "Entity.h"
#include "Village.h"
#include "VillageDoorInfo.h"
#include "Chunk.h"
#include "ExtendedBlockStorage.h"
#include "WorldHeight.h"
#include "World.h"
#include "java/Arithmetic.h"

VillageCollection::VillageCollection(World *world) : worldObj(world), tickCounter(0)
{
}

VillageCollection::~VillageCollection() = default;

void VillageCollection::addVillagerPosition(int_t x, int_t y, int_t z)
{
	if (villagerPositionsList.size() <= 64 && !isVillagerPositionPresent(x, y, z))
		villagerPositionsList.emplace_back(x, y, z);
}

void VillageCollection::tick()
{
	tickCounter = JavaArithmetic::intAdd(tickCounter, 1);
	for (const auto &village : villageList)
		village->tick(tickCounter);
	removeAnnihilatedVillages();
	dropOldestVillagerPosition();
	addNewDoorsToVillageOrCreateVillage();
}

const std::vector<std::unique_ptr<Village>> &VillageCollection::getVillageList() const
{
	return villageList;
}

Village *VillageCollection::findNearestVillage(int_t x, int_t y, int_t z, int_t radius) const
{
	Village *best = nullptr;
	float bestDistance = std::numeric_limits<float>::max();
	for (const auto &village : villageList)
	{
		ChunkCoordinates center = village->getCenter();
		float distance = center.getDistanceSquared(x, y, z);
		if (distance < bestDistance)
		{
			const int_t allowed = JavaArithmetic::intAdd(radius, village->getVillageRadius());
			if (distance <= static_cast<float>(JavaArithmetic::intMul(allowed, allowed)))
			{
				best = village.get();
				bestDistance = distance;
			}
		}
	}
	return best;
}

void VillageCollection::onEntityRemoved(Entity *entity)
{
	for (const auto &village : villageList)
		village->onEntityRemoved(entity);
}

void VillageCollection::removeAnnihilatedVillages()
{
	for (auto it = villageList.begin(); it != villageList.end();)
	{
		if ((*it)->isAnnihilated())
			it = villageList.erase(it);
		else
			++it;
	}
}

void VillageCollection::dropOldestVillagerPosition()
{
	if (villagerPositionsList.empty())
		return;
	ChunkCoordinates position = villagerPositionsList.front();
	villagerPositionsList.erase(villagerPositionsList.begin());
	addUnassignedWoodenDoorsAroundToNewDoorsList(position);
}

void VillageCollection::addNewDoorsToVillageOrCreateVillage()
{
	for (auto &ownedDoor : newDoors)
	{
		VillageDoorInfo *door = ownedDoor.get();
		bool assigned = false;
		for (const auto &village : villageList)
		{
			ChunkCoordinates center = village->getCenter();
			int_t distance = JavaArithmetic::doubleToInt(
				center.getEuclideanDistanceTo(door->posX, door->posY, door->posZ));
			if (distance <= JavaArithmetic::intAdd(32, village->getVillageRadius()))
			{
				village->addVillageDoorInfo(ownedDoor.release());
				assigned = true;
				break;
			}
		}
		if (!assigned)
		{
			std::unique_ptr<Village> village(new Village(worldObj));
			village->addVillageDoorInfo(ownedDoor.release());
			villageList.push_back(std::move(village));
		}
	}
	newDoors.clear();
}

void VillageCollection::addUnassignedWoodenDoorsAroundToNewDoorsList(const ChunkCoordinates &position)
{
	const int_t minX = JavaArithmetic::intSub(position.x, 16);
	const int_t maxX = JavaArithmetic::intAdd(position.x, 16);
	const int_t minY = JavaArithmetic::intSub(position.y, 4);
	const int_t maxY = JavaArithmetic::intAdd(position.y, 4);
	const int_t minZ = JavaArithmetic::intSub(position.z, 16);
	const int_t maxZ = JavaArithmetic::intAdd(position.z, 16);
	// The box is 32 by 8 by 32: 8192 blocks, each asked for through the world
	// (bounds, chunk lookup, section lookup), for the handful of doors a
	// village has. That was one 60 ms tick every time a villager reported
	// in. The columns that hold a door at all are found first, straight from
	// the chunk sections (and skipping the empty ones); the search below then runs
	// in its original order over those columns only, so what it finds and
	// the order it finds it in are unchanged.
	std::uint32_t columnHasDoor[32] = {};
	bool anyDoor = false;
	if (worldObj != nullptr && Block::doorWood != nullptr)
	{
		const int_t doorId = Block::doorWood->blockID;
		for (int_t chunkX = JavaArithmetic::intShr(minX, 4); chunkX <= JavaArithmetic::intShr(maxX - 1, 4); ++chunkX)
			for (int_t chunkZ = JavaArithmetic::intShr(minZ, 4); chunkZ <= JavaArithmetic::intShr(maxZ - 1, 4); ++chunkZ)
			{
				Chunk *chunk = worldObj->getChunkIfExists(chunkX, chunkZ);
				if (chunk == nullptr)
					continue;
				ExtendedBlockStorage *const *sections = chunk->getBlockStorageArray();
				const int_t x0 = std::max(minX, chunkX * 16), x1 = std::min(maxX, chunkX * 16 + 16);
				const int_t z0 = std::max(minZ, chunkZ * 16), z1 = std::min(maxZ, chunkZ * 16 + 16);
				for (int_t y = std::max<int_t>(minY, 0); y < maxY && y < WorldHeight::HEIGHT; ++y)
				{
					const ExtendedBlockStorage *section = sections[y >> 4];
					if (section == nullptr)
						continue;
					if (section->getIsEmpty())
						continue; // all air
					for (int_t z = z0; z < z1; ++z)
						for (int_t x = x0; x < x1; ++x)
							if (section->getExtBlockID(x & 15, y & 15, z & 15) == doorId)
							{
								columnHasDoor[x - minX] |= 1u << (z - minZ);
								anyDoor = true;
							}
				}
			}
	}
	if (!anyDoor)
		return;
	for (int_t x = minX; x < maxX; ++x)
		for (int_t y = minY; y < maxY; ++y)
			for (int_t z = minZ; z < maxZ; ++z)
			{
				if ((columnHasDoor[x - minX] & (1u << (z - minZ))) == 0)
					continue;
				if (!isWoodenDoorAt(x, y, z))
					continue;
				VillageDoorInfo *door = getVillageDoorAt(x, y, z);
				if (door == nullptr)
					addDoorToNewListIfAppropriate(x, y, z);
				else
					door->lastActivityTimestamp = tickCounter;
			}
}

VillageDoorInfo *VillageCollection::getVillageDoorAt(int_t x, int_t y, int_t z) const
{
	for (const auto &door : newDoors)
		if (door->posX == x && door->posZ == z && JavaArithmetic::intAbs(JavaArithmetic::intSub(door->posY, y)) <= 1)
			return door.get();
	for (const auto &village : villageList)
	{
		VillageDoorInfo *door = village->getVillageDoorAt(x, y, z);
		if (door != nullptr)
			return door;
	}
	return nullptr;
}

void VillageCollection::addDoorToNewListIfAppropriate(int_t x, int_t y, int_t z)
{
	if (worldObj == nullptr || Block::doorWood == nullptr)
		return;
	BlockDoor *doorBlock = dynamic_cast<BlockDoor *>(Block::doorWood);
	if (doorBlock == nullptr)
		return;
	int_t orientation = doorBlock->getDoorOrientation(worldObj, x, y, z);
	int_t skyScore = 0;
	if (orientation != 0 && orientation != 2)
	{
		for (int_t offset = -5; offset < 0; ++offset)
			if (worldObj->canBlockSeeTheSky(x, y, JavaArithmetic::intAdd(z, offset))) --skyScore;
		for (int_t offset = 1; offset <= 5; ++offset)
			if (worldObj->canBlockSeeTheSky(x, y, JavaArithmetic::intAdd(z, offset))) ++skyScore;
		if (skyScore != 0)
			newDoors.emplace_back(new VillageDoorInfo(x, y, z, 0, skyScore > 0 ? -2 : 2, tickCounter));
	}
	else
	{
		for (int_t offset = -5; offset < 0; ++offset)
			if (worldObj->canBlockSeeTheSky(JavaArithmetic::intAdd(x, offset), y, z)) --skyScore;
		for (int_t offset = 1; offset <= 5; ++offset)
			if (worldObj->canBlockSeeTheSky(JavaArithmetic::intAdd(x, offset), y, z)) ++skyScore;
		if (skyScore != 0)
			newDoors.emplace_back(new VillageDoorInfo(x, y, z, skyScore > 0 ? -2 : 2, 0, tickCounter));
	}
}

bool VillageCollection::isVillagerPositionPresent(int_t x, int_t y, int_t z) const
{
	for (const ChunkCoordinates &position : villagerPositionsList)
		if (position.x == x && position.y == y && position.z == z)
			return true;
	return false;
}

bool VillageCollection::isWoodenDoorAt(int_t x, int_t y, int_t z) const
{
	return worldObj != nullptr && Block::doorWood != nullptr && worldObj->getBlockId(x, y, z) == Block::doorWood->blockID;
}

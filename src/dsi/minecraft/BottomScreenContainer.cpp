// See BottomScreenContainer.h.
#ifdef DSI_PLATFORM

#include "dsi/minecraft/BottomScreenContainer.h"
#include "dsi/minecraft/BottomScreenHud.h"

#include "net/minecraft/src/Block.h"
#include "net/minecraft/src/Container.h"
#include "net/minecraft/src/EntityPlayerSP.h"
#include "net/minecraft/src/FontRenderer.h"
#include "net/minecraft/src/InventoryPlayer.h"
#include "net/minecraft/src/Item.h"
#include "net/minecraft/src/ItemStack.h"
#include "client/Minecraft.h"
#include "net/minecraft/src/RenderBlocks.h"
#include "net/minecraft/src/RenderEngine.h"
#include "net/minecraft/src/Slot.h"

#include <cstring>
#include <vector>

void dsiDescribeStack(ItemStack *stack, DsiHudSlot &slot)
{
	Item *item = stack != nullptr ? stack->getItem() : nullptr;
	if (item == nullptr)
		return;
	const int id = stack->itemID;
	const int damage = stack->getItemDamage();
	Block *block = id >= 0 && id < 256 ? Block::blocksList[id] : nullptr;
	if (block != nullptr && RenderBlocks::renderItemIn3d(block->getRenderType()))
	{
		// The faces the inventory shows: top, south and east. Only grass
		// tints its top alone; anything else tinted (leaves) is tinted all over.
		const std::uint32_t tint = static_cast<std::uint32_t>(block->getRenderColor(damage)) & 0xffffffu;
		const bool topOnly = id == 2; // grass
		slot.kind = 2;
		slot.atlas = 0;
		slot.tile[0] = static_cast<std::uint8_t>(block->getBlockTextureFromSideAndMetadata(1, damage));
		slot.tile[1] = static_cast<std::uint8_t>(block->getBlockTextureFromSideAndMetadata(3, damage));
		slot.tile[2] = static_cast<std::uint8_t>(block->getBlockTextureFromSideAndMetadata(5, damage));
		slot.tint[0] = tint;
		slot.tint[1] = slot.tint[2] = topOnly ? 0xffffffu : tint;
	}
	else
	{
		slot.kind = 1;
		slot.atlas = id < 256 ? 0 : 1;
		slot.tile[0] = static_cast<std::uint8_t>(stack->getIconIndex());
		slot.tint[0] = static_cast<std::uint32_t>(item->getColorFromDamage(damage, 0)) & 0xffffffu;
	}
	slot.count = static_cast<std::uint8_t>(stack->stackSize > 99 ? 99 : stack->stackSize < 0 ? 0 : stack->stackSize);
	slot.bar = -1;
	if (stack->isItemDamaged() && stack->getMaxDamage() > 0)
		slot.bar = static_cast<std::int8_t>(13 - stack->getItemDamageForDisplay() * 13 / stack->getMaxDamage());
}

namespace
{
void copyAscii(const std::string &text, char *out, std::size_t size)
{
	std::size_t length = 0;
	for (char c : text)
		if (c >= 32 && c < 127 && length + 1 < size)
			out[length++] = c;
	out[length] = 0;
}
}

// Looked up only when the stack changes: a name is a translation and a string
// built on the heap.
void dsiCopyStackName(ItemStack *stack, char *out, std::size_t size)
{
	static int nameFor = -1;
	static char name[32] = {0};
	const int key = stack != nullptr ? (stack->itemID << 16) | (stack->getItemDamage() & 0xffff) : -1;
	if (key != nameFor)
	{
		nameFor = key;
		name[0] = 0;
		if (stack != nullptr && stack->getItem() != nullptr)
			copyAscii(stack->getItem()->getItemDisplayName(stack), name, sizeof(name));
	}
	std::memset(out, 0, size);
	std::strncpy(out, name, size - 1);
}

void dsiShowContainerOnBottomScreen(Minecraft *mc, Container *container, int xSize, int ySize, Slot *selected,
	const DsiContainerExtras &extras)
{
	const std::vector<Slot *> &slots = container->slots;
	const int count = static_cast<int>(slots.size()) < kDsiContainerMaxSlots ? static_cast<int>(slots.size())
		: kDsiContainerMaxSlots;
	DsiContainerState &state = dsiBottomContainerBegin();
	if (count == 0)
		return;

	// The screen's panel goes at the bottom with a line for an item's name
	// above it. A double chest is taller than the screen: its rows are then
	// closed up, which leaves no room for the labels, the name or anything
	// else between them.
	const bool whole = ySize <= 192 - 12;
	int rowY[16], rowTo[16];
	int rows = 0;
	if (!whole)
	{
		for (int i = 0; i < count; ++i)
		{
			const int y = slots[i]->yDisplayPosition;
			int at = 0;
			while (at < rows && rowY[at] < y)
				++at;
			if (at < rows && rowY[at] == y)
				continue;
			if (rows == 16)
				break;
			for (int move = rows; move > at; --move)
				rowY[move] = rowY[move - 1];
			rowY[at] = y;
			++rows;
		}
		for (int i = 0; i < rows; ++i)
		{
			const int gap = i == 0 ? 0 : rowY[i] - rowY[i - 1];
			rowTo[i] = i == 0 ? 4 : rowTo[i - 1] + (gap > 20 ? 20 : gap);
		}
	}
	const int panelH = whole ? ySize : rowTo[rows - 1] + 16 + 4;
	const int panelX = (256 - xSize) / 2;
	const int panelY = whole ? 192 - panelH : panelH < 192 ? (192 - panelH) / 2 : 0;

	state.slotCount = static_cast<std::uint8_t>(count);
	state.panelX = static_cast<std::uint8_t>(panelX);
	state.panelY = static_cast<std::uint8_t>(panelY);
	state.panelW = static_cast<std::uint8_t>(xSize);
	state.panelH = static_cast<std::uint8_t>(panelH);
	state.heldX = static_cast<std::uint8_t>((panelX - 16) / 2);
	state.heldY = static_cast<std::uint8_t>(panelY + 8);
	state.nameY = static_cast<std::uint8_t>(whole ? (panelY - 8) / 2 : 0);
	static CachedTextureId terrainTexture, itemsTexture;
	state.terrainTexture = terrainTexture.get(mc->renderEngine, "/terrain.png");
	state.itemsTexture = itemsTexture.get(mc->renderEngine, "/gui/items.png");
	state.fontTexture = mc->fontRenderer->fontTextureName;

	for (int i = 0; i < count; ++i)
	{
		Slot *slot = slots[i];
		DsiContainerSlot &out = state.slots[i];
		int y = slot->yDisplayPosition;
		if (!whole)
			for (int row = 0; row < rows; ++row)
				if (rowY[row] == y)
				{
					y = rowTo[row];
					break;
				}
		out.x = static_cast<std::uint8_t>(panelX + slot->xDisplayPosition);
		out.y = static_cast<std::uint8_t>(panelY + y);
		out.selected = slot == selected;
		ItemStack *stack = slot->getStack();
		if (stack != nullptr)
			dsiDescribeStack(stack, out.item);
		else if (slot->getBackgroundIconIndex() >= 0)
		{
			out.item.kind = 3;
			out.item.atlas = 1;
			out.item.tile[0] = static_cast<std::uint8_t>(slot->getBackgroundIconIndex());
			out.item.bar = -1;
		}
	}

	ItemStack *held = mc->thePlayer->inventory->getItemStack();
	dsiDescribeStack(held, state.held);
	ItemStack *named = held != nullptr ? held : selected != nullptr ? selected->getStack() : nullptr;
	dsiCopyStackName(named, state.name, sizeof(state.name));

	for (int i = 0; i < extras.buttonCount; ++i)
	{
		const DsiContainerExtras::Button &from = extras.buttons[i];
		DsiContainerButton &to = state.buttons[i];
		to.x = static_cast<std::uint8_t>(panelX + from.x);
		to.y = static_cast<std::uint8_t>(panelY + from.y);
		to.w = static_cast<std::uint8_t>(from.w);
		to.h = static_cast<std::uint8_t>(from.h);
		to.enabled = from.enabled;
		std::strncpy(to.text, from.text, sizeof(to.text) - 1);
	}

	if (whole)
	{
		for (int i = 0; i < extras.labelCount; ++i)
		{
			state.labels[i].x = static_cast<std::uint8_t>(panelX + extras.labels[i].x);
			state.labels[i].y = static_cast<std::uint8_t>(panelY + extras.labels[i].y);
			copyAscii(*extras.labels[i].text, state.labels[i].text, sizeof(state.labels[i].text));
		}
		for (int i = 0; i < extras.gaugeCount; ++i)
		{
			state.gauges[i].kind = static_cast<std::uint8_t>(extras.gauges[i].kind);
			state.gauges[i].x = static_cast<std::uint8_t>(panelX + extras.gauges[i].x);
			state.gauges[i].y = static_cast<std::uint8_t>(panelY + extras.gauges[i].y);
			state.gauges[i].filled = static_cast<std::uint8_t>(extras.gauges[i].filled);
		}
	}
}

#endif // DSI_PLATFORM

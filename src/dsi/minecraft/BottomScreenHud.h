#pragma once

// The DS's bottom screen: the in-game HUD (hotbar, health, hunger, armour,
// air, experience) and, while one is open, a container screen (inventory,
// chest, crafting table, furnace, dispenser, brewing stand, enchanting table,
// the creative inventory) or any other screen (BottomScreenMenu.h). It is drawn
// with the 2D engine
// (one 256-colour picture) and only touched where what it shows changes, so it
// costs nothing in an ordinary frame. Drawn on the top screen through the 3D
// engine, the HUD alone took about a quarter of every frame on a real DS.
//
// The game describes what belongs there each frame -- a DsiHudState
// (GuiIngame.cpp) or a DsiContainerState (BottomScreenContainer.cpp) -- and the
// screen is brought up to date from it at vertical blank (Display_dsi.cpp).

#include <cstdint>

// Hotbar placement on the 256x192 bottom screen, shared with touch input.
constexpr int kDsiHudHotbarLeft = 2;
constexpr int kDsiHudHotbarTop = 162;
constexpr int kDsiHudSlotSize = 28;

struct DsiHudSlot
{
	std::uint8_t kind;    // 0 empty, 1 a flat icon, 2 a block drawn as a cube,
	                      // 3 the outline an empty slot shows (armour), a flat icon
	std::uint8_t atlas;   // 0 terrain.png, 1 gui/items.png
	std::uint8_t tile[3]; // flat: tile[0]. Cube: top, left face, right face
	std::uint8_t count;   // printed when above 1
	std::int8_t bar;      // durability bar, 0..13 lit pixels; -1 for none
	std::uint8_t pad;
	std::uint32_t tint[3]; // 0xRRGGBB a face is multiplied by
};

struct DsiHudState
{
	std::uint8_t active;     // in a world
	std::uint8_t showStatus; // survival: health, hunger and so on are shown
	std::uint8_t selected;   // hotbar slot in hand
	std::uint8_t poisoned, hungry, hardcore;
	std::uint8_t showXp;
	std::uint8_t saving;     // the autosave is writing
	std::int16_t health, food, armor;
	std::int16_t bubbles, poppedBubbles; // air: -1 when not under water
	std::int16_t xpFilled;               // 0..1000
	std::int16_t xpLevel;
	std::int16_t pad2;
	std::int32_t terrainTexture, itemsTexture, iconsTexture, fontTexture;
	DsiHudSlot slots[9];
	char itemName[32]; // name of what is in hand, ASCII
	char coords[24];   // the player's block position, shown at the top right
	char locator[32];  // the End: where the dragon or the exit portal is, under coords
};

// Compared byte for byte against what is on screen: build it in memory that
// was zeroed first.
void dsiBottomHudSetState(const DsiHudState& state);

// ---- a container screen ------------------------------------------------------

constexpr int kDsiContainerMaxSlots = 92; // a double chest has 90

struct DsiContainerSlot
{
	DsiHudSlot item;
	std::uint8_t x, y;     // top left of the 16x16 icon, in screen pixels
	std::uint8_t selected; // the D-pad cursor is on it
	std::uint8_t pad;
};

struct DsiContainerLabel
{
	std::uint8_t x, y;
	char text[22]; // ASCII; empty for none
};

struct DsiContainerGauge
{
	std::uint8_t kind; // 0 none, 1 progress arrow (filled 0..24), 2 flame (filled 0..14),
	                   // 3 brewing: an arrow pointing down (0..28), 4 bubbles rising (0..29)
	std::uint8_t x, y;
	std::uint8_t filled;
};

// Something to touch that is not a slot: an enchantment on offer, the creative
// inventory's scrolling.
struct DsiContainerButton
{
	std::uint8_t x, y, w, h; // w 0 for none
	std::uint8_t enabled;
	char text[19]; // ASCII
};
constexpr int kDsiContainerButtons = 3;

struct DsiContainerState
{
	std::uint8_t slotCount;
	std::uint8_t panelX, panelY, panelW, panelH;
	std::uint8_t heldX, heldY; // where the stack being carried is shown
	std::uint8_t nameY;        // line for an item's name; 0 when there is no room
	std::int32_t terrainTexture, itemsTexture, fontTexture;
	DsiHudSlot held; // the stack being carried
	char name[32];   // of the carried stack, or else of the selected slot's
	DsiContainerLabel labels[2];
	DsiContainerGauge gauges[2];
	DsiContainerButton buttons[kDsiContainerButtons];
	DsiContainerSlot slots[kDsiContainerMaxSlots];
};

// The container to show from the next flush on, zeroed: fill it in. Call it
// every frame the container is open; the HUD comes back when it stops.
DsiContainerState& dsiBottomContainerBegin();

// Redraws whatever differs. Call at vertical blank: it reads texture memory.
void dsiBottomHudFlush();

// A touch has just landed at (x, y) while a container is shown.
void dsiBottomContainerTouchDown(int x, int y);

// Index of the container slot touched since the last call, or -1.
int dsiBottomContainerTakeTouchedSlot();
// Likewise for its buttons.
int dsiBottomContainerTakeTouchedButton();

// A touch has just landed at (x, y). True if it was on the HUD (a hotbar
// slot), in which case it must not also turn the camera.
bool dsiBottomHudTouchDown(int x, int y);

// The hotbar slot touched since the last call, or -1.
int dsiBottomHudTakeSelectedSlot();

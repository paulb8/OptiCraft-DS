// See BottomScreenHud.h.
//
// Video memory: one 256x192 picture of 256 colours, 48 KB, which is banks H
// and I end to end. Neither bank was in use, so this takes nothing from the 3D
// engine's texture memory. Everything is drawn into that picture in software:
// item icons too, since a full chest shows far more of them than the 2D
// engine has sprite palettes for.
#ifdef DSI_PLATFORM

#include "platform/StaticLocal.h"
#include "dsi/minecraft/BottomScreenHud.h"
#include "dsi/minecraft/BottomScreenMenu.h"
#include "dsi/minecraft/BottomScreenSurface.h"
#include "dsi/DsiEarlyInit.h"

#include <nds.h>

#include <cstddef>
#include <cstring>

namespace dsisurface
{
// ---- the drawing surface ----------------------------------------------------

constexpr std::uint16_t kPalette[kFixedColours] = {
	RGB15(9, 9, 10),   RGB15(3, 3, 4),    RGB15(0, 0, 0),    RGB15(7, 7, 7),
	RGB15(17, 17, 17), RGB15(24, 24, 24), RGB15(31, 31, 31), RGB15(28, 3, 3),
	RGB15(16, 0, 0),   RGB15(31, 24, 24), RGB15(20, 12, 5),  RGB15(11, 6, 2),
	RGB15(29, 23, 9),  RGB15(16, 31, 4),  RGB15(5, 12, 1),   RGB15(11, 19, 31),
	RGB15(31, 17, 2),  RGB15(12, 12, 13),
};

// Whole cells where it can: a cell is two pixels.
void fill(int x, int y, int w, int h, int colour)
{
	int x1 = x + w, y1 = y + h;
	if (x < 0) x = 0;
	if (y < 0) y = 0;
	if (x1 > 256) x1 = 256;
	if (y1 > 192) y1 = 192;
	if (x >= x1)
		return;
	const std::uint16_t both = static_cast<std::uint16_t>(colour * 0x0101);
	for (int row = y; row < y1; ++row)
	{
		int col = x;
		if (col & 1)
			plot(col++, row, colour);
		std::uint16_t* cell = BG_GFX_SUB + row * 128 + (col >> 1);
		for (; col + 1 < x1; col += 2)
			*cell++ = both;
		if (col < x1)
			plot(col, row, colour);
	}
}

void frame(int x, int y, int w, int h, int colour)
{
	fill(x, y, w, 1, colour);
	fill(x, y + h - 1, w, 1, colour);
	fill(x, y, 1, h, colour);
	fill(x + w - 1, y, 1, h, colour);
}

// Palette entries from kFixedColours up are given to colours in the order
// icons ask for them, and all taken back when the screen is cleared. If they
// run out, a colour gets the nearest one there is.
int g_paletteUsed = kFixedColours;
int g_iconsSincePaletteReset = 0;
namespace
{
struct
{
	std::uint16_t colour;
	std::uint8_t index;
	std::uint8_t valid;
} g_colourCache[256];
}

void resetPalette()
{
	g_paletteUsed = kFixedColours;
	g_iconsSincePaletteReset = 0;
	std::memset(g_colourCache, 0, sizeof(g_colourCache));
}

int colourIndex(std::uint16_t colour)
{
	colour &= 0x7FFF;
	auto& cached = g_colourCache[(colour ^ (colour >> 5) ^ (colour >> 10)) & 255];
	if (cached.valid && cached.colour == colour)
		return cached.index;

	int index = 0;
	while (index < g_paletteUsed && BG_PALETTE_SUB[index] != colour)
		++index;
	if (index == g_paletteUsed)
	{
		if (g_paletteUsed < 256)
			BG_PALETTE_SUB[g_paletteUsed++] = colour;
		else
		{
			int bestDistance = 1 << 30;
			for (int i = 0; i < 256; ++i)
			{
				const std::uint16_t have = BG_PALETTE_SUB[i];
				const int dr = red(colour) - red(have);
				const int dg = green(colour) - green(have);
				const int db = blue(colour) - blue(have);
				const int distance = dr * dr * 3 + dg * dg * 4 + db * db * 2;
				if (distance < bestDistance)
				{
					bestDistance = distance;
					index = i;
				}
			}
		}
	}
	cached.colour = colour;
	cached.index = static_cast<std::uint8_t>(index);
	cached.valid = 1;
	return index;
}

// ---- text -------------------------------------------------------------------

// The game's own font (font/default.png, 16 glyphs a row, 16 rows), one bit a
// pixel, copied out of texture memory the first time it is needed. A glyph's
// place in the sheet is its code here; for ASCII that is the character.
std::uint8_t g_glyphs[256][8];
std::uint8_t g_glyphWidth[256];
bool g_fontReady = false;

void loadFont(int texture)
{
	static std::uint16_t row[128 * 8]; // 2 KB, not on the stack
	int width = 0;
	for (int line = 0; line < 16; ++line)
	{
		if (!dsiReadTextureTexels(texture, 0, line * 8, 128, 8, row, &width) || width != 128)
			return;
		for (int column = 0; column < 16; ++column)
		{
			const int code = line * 16 + column;
			int rightmost = -1;
			for (int y = 0; y < 8; ++y)
			{
				std::uint8_t bits = 0;
				for (int x = 0; x < 8; ++x)
					if (row[y * 128 + column * 8 + x] & 0x8000)
					{
						bits |= static_cast<std::uint8_t>(1u << x);
						if (x > rightmost)
							rightmost = x;
					}
				g_glyphs[code][y] = bits;
			}
			g_glyphWidth[code] = static_cast<std::uint8_t>(code == 32 ? 4 : rightmost + 2);
		}
	}
	g_fontReady = true;
}

int textWidth(const char* text)
{
	int width = 0;
	for (; *text; ++text)
		if (*text >= 32 && *text < 127)
			width += g_glyphWidth[static_cast<unsigned char>(*text)];
	return width;
}

void drawGlyphs(int x, int y, const char* text, int colour)
{
	for (; *text; ++text)
	{
		if (*text < 32 || *text >= 127)
			continue;
		const std::uint8_t* glyph = g_glyphs[static_cast<unsigned char>(*text)];
		for (int row = 0; row < 8; ++row)
			for (int col = 0; col < 8; ++col)
				if (glyph[row] & (1u << col))
					plot(x + col, y + row, colour);
		x += g_glyphWidth[static_cast<unsigned char>(*text)];
	}
}

void drawText(int x, int y, const char* text, int colour)
{
	drawGlyphs(x + 1, y + 1, text, kBlack);
	drawGlyphs(x, y, text, colour);
}
} // namespace dsisurface

namespace
{
using namespace dsisurface;

// ---- status sprites from gui/icons.png --------------------------------------

// A 9x9 sprite of icons.png, copied out of texture memory.
struct StatusSprite
{
	std::uint16_t texel[81];
	bool loaded = false;

	void load(int texture, int u, int v)
	{
		int width = 0;
		loaded = dsiReadTextureTexels(texture, u, v, 9, 9, texel, &width) && width == 256;
	}

	// Drawn at twice its size. Where it is clear the surface is left alone,
	// so sprites can be layered as the game does (heart outline, then the heart).
	void draw(int x, int y) const
	{
		if (!loaded)
			return;
		for (int row = 0; row < 9; ++row)
			for (int col = 0; col < 9; ++col)
			{
				const std::uint16_t colour = texel[row * 9 + col];
				if (colour & 0x8000)
					fill(x + col * 2, y + row * 2, 2, 2, colourIndex(colour));
			}
	}
};

// ---- item icons -------------------------------------------------------------

inline std::uint16_t shade(std::uint16_t texel, std::uint32_t tint, int brightness256)
{
	const int r = red(texel) * static_cast<int>((tint >> 16) & 255) / 255 * brightness256 / 256;
	const int g = green(texel) * static_cast<int>((tint >> 8) & 255) / 255 * brightness256 / 256;
	const int b = blue(texel) * static_cast<int>(tint & 255) / 255 * brightness256 / 256;
	return static_cast<std::uint16_t>(0x8000 | r | (g << 5) | (b << 10));
}

// One atlas tile (at most 16x16 texels; a larger pack's is sampled down).
struct Face
{
	const std::uint16_t* texel = nullptr;
	int size = 0;

	// u, v in 0..255 across the face
	std::uint16_t at(int u, int v) const
	{
		return texel[(v * size >> 8) * size + (u * size >> 8)];
	}
};

// Texture memory can only be read in the first lines of vertical blank (see
// waitForTextureWriteWindow() in RenderAPI_DSI.cpp): a read at any other time
// waits for the next one, a whole display refresh. Drawing an icon takes far
// longer than reading its tiles, so a flush first reads the tiles of as many
// icons as the moment allows, then draws them. Icons that did not get their
// turn are picked up by the next flush; an inventory fills in over a few frames.
constexpr int kVblankFirstLine = 192;
constexpr int kLastLineToStartReading = 201;
int g_flushesWithoutAnIcon = 0;

class IconBatch
{
public:
	enum Result { kQueued, kLater, kNever };

	struct Job
	{
		DsiHudSlot slot;
		int tag;
		Face faces[3];
	};

	Job jobs[16];
	int count = 0;
	bool missedTheWindow = false;

	// Reads the tiles `slot` is drawn from. kLater: not in this flush.
	// kNever: its texture is not there to read.
	Result add(const DsiHudSlot& slot, int terrainTexture, int itemsTexture, int tag)
	{
		if (count == static_cast<int>(sizeof(jobs) / sizeof(jobs[0])))
			return kLater;
		const int line = REG_VCOUNT;
		const bool windowOpen = line >= kVblankFirstLine && line <= kLastLineToStartReading;
		// Never getting the window (a frame that always arrives late) must not
		// leave the screen without icons: then one is read anyway, at the
		// price of the wait.
		if (!windowOpen && !(count == 0 && g_flushesWithoutAnIcon >= 3))
		{
			missedTheWindow = true;
			return kLater;
		}

		const int texture = slot.atlas == 0 ? terrainTexture : itemsTexture;
		const int faces = slot.kind == 2 ? 3 : 1;
		const int usedBefore = used;
		Job& job = jobs[count];
		for (int i = 0; i < faces; ++i)
		{
			const Result result = load(texture, slot.tile[i], job.faces[i]);
			if (result != kQueued)
			{
				used = usedBefore;
				return result;
			}
		}
		job.slot = slot;
		job.tag = tag;
		++count;
		return kQueued;
	}

private:
	std::uint16_t arena[1536]; // 24 tiles of 8x8, what a DS Lite's atlases hold
	int used = 0;

	Result load(int texture, int tile, Face& face)
	{
		int width = 0;
		if (texture <= 0 || !dsiReadTextureTexels(texture, 0, 0, 0, 0, nullptr, &width))
			return kNever;
		const int tileSize = width / 16;
		if (tileSize < 1)
			return kNever;
		const int size = tileSize > 16 ? 16 : tileSize;
		if (used + size * size > static_cast<int>(sizeof(arena) / sizeof(arena[0])))
			return kLater;
		std::uint16_t* out = arena + used;
		const int left = (tile & 15) * tileSize, top = (tile >> 4) * tileSize;
		if (tileSize <= 16)
		{
			if (!dsiReadTextureTexels(texture, left, top, size, size, out, nullptr))
				return kNever;
		}
		else
			for (int y = 0; y < 16; ++y)
				for (int x = 0; x < 16; ++x)
					if (!dsiReadTextureTexels(texture, left + x * tileSize / 16, top + y * tileSize / 16, 1, 1,
						&out[y * 16 + x], nullptr))
						return kNever;
		face.texel = out;
		face.size = size;
		used += size * size;
		return kQueued;
	}
};

constexpr int kMaxIconSize = 24;

// Renders a job's icon into `out` (`size` squared, 0 = clear).
void renderIcon(const IconBatch::Job& job, int size, std::uint16_t* out)
{
	std::memset(out, 0, sizeof(std::uint16_t) * size * size);
	const DsiHudSlot& slot = job.slot;
	if (slot.kind != 2)
	{
		const Face& face = job.faces[0];
		const std::uint32_t tint = slot.kind == 1 ? slot.tint[0] : 0xffffffu;
		for (int y = 0; y < size; ++y)
			for (int x = 0; x < size; ++x)
			{
				const std::uint16_t texel = face.at(x * 256 / size, y * 256 / size);
				if (texel & 0x8000)
					out[y * size + x] = shade(texel, tint, 256);
			}
		return;
	}

	// A cube seen from above one corner, the way the game draws blocks in the
	// inventory: the top is a rhombus over the upper half, the two visible
	// sides hang below it, one lit less than the other.
	const int half = size / 2;
	const int quarter = size / 4;
	for (int y = 0; y < half; ++y)
		for (int x = 0; x < size; ++x)
		{
			// In half-pixel units about the rhombus's centre.
			const int dx = 2 * x + 1 - size;
			const int dy = 2 * (2 * y + 1 - half);
			const int u = (dx + dy + size) * 256 / (2 * size);
			const int v = (dy - dx + size) * 256 / (2 * size);
			if (u < 0 || u > 255 || v < 0 || v > 255)
				continue;
			const std::uint16_t texel = job.faces[0].at(u, v);
			if (texel & 0x8000)
				out[y * size + x] = shade(texel, slot.tint[0], 256);
		}
	for (int side = 0; side < 2; ++side)
	{
		const Face& face = job.faces[1 + side];
		for (int column = 0; column < half; ++column)
		{
			const int x = side == 0 ? column : half + column;
			// The side's top edge runs down towards the middle of the icon.
			const int top = side == 0 ? quarter + column / 2 : half - (column + 1) / 2;
			for (int row = 0; row < half; ++row)
			{
				const int y = top + row;
				if (y >= size)
					break;
				const std::uint16_t texel = face.at(column * 256 / half, row * 256 / half);
				if (texel & 0x8000)
					out[y * size + x] = shade(texel, slot.tint[1 + side], side == 0 ? 205 : 154);
			}
		}
	}
}

void drawIcon(const IconBatch::Job& job, int x, int y, int size)
{
	std::uint16_t icon[kMaxIconSize * kMaxIconSize];
	renderIcon(job, size, icon);
	for (int row = 0; row < size; ++row)
		for (int col = 0; col < size; ++col)
			if (icon[row * size + col] & 0x8000)
				plot(x + col, y + row, colourIndex(icon[row * size + col]));
	++g_iconsSincePaletteReset;
}

void twoDigits(int value, char* text)
{
	int length = 0;
	if (value >= 10)
		text[length++] = static_cast<char>('0' + value / 10 % 10);
	text[length++] = static_cast<char>('0' + value % 10);
	text[length] = 0;
}

// ---- the HUD ----------------------------------------------------------------

// From the hotbar upwards: experience bar and level, hunger, health, armour,
// air, and the name of what is in hand. Status sprites are 18 pixels (twice
// their 9), ten to a row, 16 apart, each row centred.
constexpr int kStatusPitch = 16;
constexpr int kStatusLeft = (256 - (9 * kStatusPitch + 18)) / 2;
constexpr int kNameY = 42;
constexpr int kAirY = 56;
constexpr int kArmorY = 78;
constexpr int kHeartsY = 100;
constexpr int kFoodY = 122;
constexpr int kXpTextY = 142;
constexpr int kXpBarY = 153;
constexpr int kHotbarIconSize = 24;

// What a slot that still has to be drawn carries in its `pad`, so that it
// never compares equal to the slot the game describes.
constexpr std::uint8_t kNotDrawn = 0xFF;

enum class Showing { Nothing, Hud, Container, Menu };

DsiHudState g_wantedHud;
DsiHudState g_shownHud;
DsiContainerState g_wantedContainer;
DsiContainerState g_shownContainer;
bool g_hudIsFresh = false;
bool g_containerIsFresh = false;
Showing g_showing = Showing::Nothing;
bool g_ready = false;
int g_touchedSlot = -1;
int g_touchedContainerSlot = -1;
int g_touchedContainerButton = -1;

void initScreen()
{
	vramSetBankH(VRAM_H_SUB_BG);
	vramSetBankI(VRAM_I_SUB_BG_0x06208000);
	videoSetModeSub(MODE_5_2D | DISPLAY_BG3_ACTIVE);
	// A 256-colour picture, shown as it is: no scaling, no scrolling. Only its
	// first 192 lines exist, which is all the screen shows.
	REG_BG3CNT_SUB = BG_BMP8_256x256 | BG_BMP_BASE(0) | BG_PRIORITY(0);
	REG_BG3PA_SUB = 1 << 8;
	REG_BG3PB_SUB = 0;
	REG_BG3PC_SUB = 0;
	REG_BG3PD_SUB = 1 << 8;
	REG_BG3X_SUB = 0;
	REG_BG3Y_SUB = 0;
	for (int i = 0; i < kFixedColours; ++i)
		BG_PALETTE_SUB[i] = kPalette[i];
	dsiMenuInit();
	g_ready = true;
}

void clearScreen()
{
	for (int i = 0; i < 128 * 192; ++i)
		BG_GFX_SUB[i] = static_cast<std::uint16_t>(kBackground * 0x0101);
	resetPalette();
	std::memset(&g_shownHud, 0, sizeof(g_shownHud));
	for (DsiHudSlot& slot : g_shownHud.slots)
		slot.pad = kNotDrawn;
	std::memset(&g_shownContainer, 0, sizeof(g_shownContainer));
	dsiMenuForget();
}

void drawCount(int right, int bottom, int count)
{
	if (count <= 1 || !g_fontReady)
		return;
	char text[4];
	twoDigits(count, text);
	drawText(right - textWidth(text), bottom - 8, text, kWhite);
}

void drawHotbarFrame(int index, bool selected)
{
	const int x = kDsiHudHotbarLeft + index * kDsiHudSlotSize;
	frame(x, kDsiHudHotbarTop, kDsiHudSlotSize, kDsiHudSlotSize, selected ? kWhite : kBlack);
	frame(x + 1, kDsiHudHotbarTop + 1, kDsiHudSlotSize - 2, kDsiHudSlotSize - 2, selected ? kWhite : kMidGrey);
}

void drawHotbarSlot(int index, const DsiHudSlot& slot, bool selected, const IconBatch::Job* icon)
{
	const int x = kDsiHudHotbarLeft + index * kDsiHudSlotSize;
	const int y = kDsiHudHotbarTop;
	fill(x, y, kDsiHudSlotSize, kDsiHudSlotSize, kSlotFill);
	drawHotbarFrame(index, selected);
	if (!icon)
		return;
	const int inset = (kDsiHudSlotSize - kHotbarIconSize) / 2;
	drawIcon(*icon, x + inset, y + inset, kHotbarIconSize);
	if (slot.bar >= 0)
	{
		const int lit = slot.bar * 20 / 13;
		fill(x + 4, y + 22, 20, 2, kBlack);
		fill(x + 4, y + 22, lit, 1, slot.bar > 6 ? kGreen : slot.bar > 3 ? kYellow : kRed);
	}
	drawCount(x + kDsiHudSlotSize - 2, y + kDsiHudSlotSize - 3, slot.count);
}

void drawStatus(const DsiHudState& state)
{
	fill(0, kAirY, 256, kFoodY + 18 - kAirY, kBackground);
	if (!state.showStatus)
		return;
	// Every sprite the rows are built from is read first, in one go: see
	// IconBatch on why reading and drawing are kept apart.
	const int icons = state.iconsTexture;
	const int heartV = state.hardcore ? 45 : 0;
	const int heartU = state.poisoned ? 88 : 52;
	const int foodU = state.hungry ? 88 : 52;
	StatusSprite heartBack, heartFull, heartHalf, foodBack, foodFull, foodHalf;
	StatusSprite armorFull, armorHalf, armorNone, bubble, bubbleBurst;
	heartBack.load(icons, 16, heartV);
	heartFull.load(icons, heartU, heartV);
	heartHalf.load(icons, heartU + 9, heartV);
	foodBack.load(icons, state.hungry ? 133 : 16, 27);
	foodFull.load(icons, foodU, 27);
	foodHalf.load(icons, foodU + 9, 27);
	if (state.armor > 0)
	{
		armorFull.load(icons, 34, 9);
		armorHalf.load(icons, 25, 9);
		armorNone.load(icons, 16, 9);
	}
	if (state.bubbles >= 0)
	{
		bubble.load(icons, 16, 18);
		bubbleBurst.load(icons, 25, 18);
	}

	for (int i = 0; i < 10; ++i)
	{
		const int x = kStatusLeft + i * kStatusPitch;
		heartBack.draw(x, kHeartsY);
		if (i * 2 + 1 < state.health)
			heartFull.draw(x, kHeartsY);
		else if (i * 2 + 1 == state.health)
			heartHalf.draw(x, kHeartsY);
	}
	for (int i = 0; i < 10; ++i)
	{
		const int x = kStatusLeft + (9 - i) * kStatusPitch; // filled from the right, as in the game
		foodBack.draw(x, kFoodY);
		if (i * 2 + 1 < state.food)
			foodFull.draw(x, kFoodY);
		else if (i * 2 + 1 == state.food)
			foodHalf.draw(x, kFoodY);
	}
	if (state.armor > 0)
		for (int i = 0; i < 10; ++i)
			(i * 2 + 1 < state.armor ? armorFull : i * 2 + 1 == state.armor ? armorHalf : armorNone)
				.draw(kStatusLeft + i * kStatusPitch, kArmorY);
	if (state.bubbles >= 0)
		for (int i = 0; i < state.bubbles + state.poppedBubbles; ++i)
			(i < state.bubbles ? bubble : bubbleBurst).draw(kStatusLeft + (9 - i) * kStatusPitch, kAirY);
}

void drawXp(const DsiHudState& state)
{
	fill(0, kXpTextY, 256, kXpBarY + 6 - kXpTextY, kBackground);
	if (!state.showXp)
		return;
	const int width = 252;
	frame(2, kXpBarY, width, 6, kBlack);
	fill(3, kXpBarY + 1, width - 2, 4, kDarkGrey);
	const int lit = (width - 2) * state.xpFilled / 1000;
	fill(3, kXpBarY + 1, lit, 3, kGreen);
	fill(3, kXpBarY + 4, lit, 1, kDarkGreen);
	if (state.xpLevel > 0 && g_fontReady)
	{
		char text[8];
		int length = 0;
		int value = state.xpLevel;
		char digits[6];
		while (value > 0 && length < 5)
		{
			digits[length++] = static_cast<char>('0' + value % 10);
			value /= 10;
		}
		for (int i = 0; i < length; ++i)
			text[i] = digits[length - 1 - i];
		text[length] = 0;
		drawText((256 - textWidth(text)) / 2, kXpTextY, text, kGreen);
	}
}

void drawName(int y, const char* name)
{
	fill(0, y, 256, 10, kBackground);
	if (name[0] && g_fontReady)
		drawText((256 - textWidth(name)) / 2, y, name, kWhite);
}

// Counts a flush that had icons to draw and could not read a single one.
void noteIconProgress(const IconBatch& batch)
{
	if (batch.count > 0 || !batch.missedTheWindow)
		g_flushesWithoutAnIcon = 0;
	else
		++g_flushesWithoutAnIcon;
}

void flushHud()
{
	if (std::memcmp(&g_wantedHud, &g_shownHud, sizeof(g_wantedHud)) == 0)
		return;
	const DsiHudState& now = g_wantedHud;
	const DsiHudState& was = g_shownHud;
	if (!g_fontReady && now.fontTexture > 0)
		loadFont(now.fontTexture);

	const bool everything = !was.active;
	const bool statusChanged = everything || now.showStatus != was.showStatus || now.health != was.health ||
		now.food != was.food || now.armor != was.armor || now.bubbles != was.bubbles ||
		now.poppedBubbles != was.poppedBubbles || now.poisoned != was.poisoned || now.hungry != was.hungry ||
		now.hardcore != was.hardcore;
	if (statusChanged)
		drawStatus(now);
	if (everything || now.showXp != was.showXp || now.xpFilled != was.xpFilled || now.xpLevel != was.xpLevel)
		drawXp(now);
	if (everything || std::memcmp(now.itemName, was.itemName, sizeof(now.itemName)) != 0)
		drawName(kNameY, now.itemName);
	if ((everything || std::memcmp(now.coords, was.coords, sizeof(now.coords)) != 0) && g_fontReady)
	{
		// Right-aligned at the top right; the old text is cleared first, it
		// may have been wider.
		const int oldWidth = everything ? 0 : textWidth(was.coords);
		const int newWidth = textWidth(now.coords);
		const int clear = (oldWidth > newWidth ? oldWidth : newWidth) + 2;
		fill(256 - 2 - clear, 2, clear, 10, kBackground);
		drawText(256 - 3 - newWidth, 3, now.coords, kWhite);
	}
	if ((everything || std::memcmp(now.locator, was.locator, sizeof(now.locator)) != 0) && g_fontReady)
	{
		// Under the coordinates, the same way.
		const int oldWidth = everything ? 0 : textWidth(was.locator);
		const int newWidth = textWidth(now.locator);
		const int clear = (oldWidth > newWidth ? oldWidth : newWidth) + 2;
		fill(256 - 2 - clear, 13, clear, 10, kBackground);
		if (now.locator[0] != '\0')
			drawText(256 - 3 - newWidth, 14, now.locator, kWhite);
	}
	if ((everything || now.saving != was.saving) && g_fontReady)
	{
		static const char kSaving[] = "Saving...";
		fill(2, 2, textWidth(kSaving) + 2, 10, kBackground);
		if (now.saving)
			drawText(3, 3, kSaving, kWhite);
	}

	// Not on the stack (3.5 KB): see platform/StaticLocal.h. The HUD and the
	// container screen are never drawn in the same flush, so they share it.
	StaticLocal<IconBatch, IconBatch> batchHolder;
	IconBatch& batch = batchHolder.get();
	bool waiting[9] = {};
	for (int i = 0; i < 9; ++i)
	{
		const bool selected = now.selected == i;
		if (std::memcmp(&now.slots[i], &was.slots[i], sizeof(DsiHudSlot)) == 0)
		{
			if (selected != (was.selected == i))
				drawHotbarFrame(i, selected);
			continue;
		}
		const IconBatch::Result result = now.slots[i].kind == 0 ? IconBatch::kNever
			: batch.add(now.slots[i], now.terrainTexture, now.itemsTexture, i);
		if (result == IconBatch::kNever)
			drawHotbarSlot(i, now.slots[i], selected, nullptr);
		waiting[i] = result == IconBatch::kLater;
	}
	for (int i = 0; i < batch.count; ++i)
	{
		const int index = batch.jobs[i].tag;
		drawHotbarSlot(index, now.slots[index], now.selected == index, &batch.jobs[i]);
	}
	noteIconProgress(batch);

	// A slot still waiting for its icon keeps what it showed, or on a fresh
	// screen an empty slot.
	const int selectedBefore = was.selected;
	DsiHudSlot before[9];
	std::memcpy(before, was.slots, sizeof(before));
	g_shownHud = g_wantedHud;
	for (int i = 0; i < 9; ++i)
	{
		if (!waiting[i])
			continue;
		g_shownHud.slots[i] = before[i];
		if (before[i].pad == kNotDrawn)
			drawHotbarSlot(i, now.slots[i], now.selected == i, nullptr);
		else if ((selectedBefore == i) != (now.selected == i))
			drawHotbarFrame(i, now.selected == i);
	}
}

// ---- a container screen ------------------------------------------------------

// The furnace's progress arrow, 22 wide and 15 high.
bool arrowCovers(int x, int y)
{
	const int fromMiddle = y < 7 ? 7 - y : y - 7;
	return x < 13 ? fromMiddle <= 2 : fromMiddle <= 21 - x;
}

// A flame, 14 wide and 14 high: each row's first and last lit column.
constexpr std::uint8_t kFlameRows[14][2] = {
	{6, 6}, {6, 7}, {5, 7}, {5, 8}, {4, 8}, {3, 9}, {3, 10},
	{2, 10}, {1, 11}, {1, 12}, {1, 12}, {1, 12}, {2, 11}, {3, 10},
};

void drawGauge(const DsiContainerGauge& gauge)
{
	if (gauge.kind == 1)
	{
		const int lit = gauge.filled * 22 / 24;
		for (int y = 0; y < 15; ++y)
			for (int x = 0; x < 22; ++x)
				if (arrowCovers(x, y))
					plot(gauge.x + x, gauge.y + y, x < lit ? kWhite : kMidGrey);
	}
	else if (gauge.kind == 2)
	{
		for (int y = 0; y < 14; ++y)
			for (int x = kFlameRows[y][0]; x <= kFlameRows[y][1]; ++x)
			{
				const bool core = y >= 7 && x > kFlameRows[y][0] + 2 && x < kFlameRows[y][1] - 2;
				plot(gauge.x + x, gauge.y + y, y < 14 - gauge.filled ? kMidGrey : core ? kYellow : kOrange);
			}
	}
	else if (gauge.kind == 3)
	{
		// An arrow pointing down, 9 wide and 28 high, lit from the top.
		for (int y = 0; y < 28; ++y)
		{
			const int half = y < 20 ? 1 : 28 - y > 4 ? 4 : 28 - y;
			for (int x = 4 - half; x <= 4 + half; ++x)
				plot(gauge.x + x, gauge.y + y, y < gauge.filled ? kWhite : kMidGrey);
		}
	}
	else if (gauge.kind == 4)
	{
		// Bubbles in a column 12 wide and 29 high, lit from the bottom.
		for (int y = 0; y < 29; ++y)
			for (int x = 0; x < 12; ++x)
			{
				const bool bubble = ((x + (y / 5) * 5) % 6 < 3) && (y % 5 < 3);
				plot(gauge.x + x, gauge.y + y, !bubble ? kLightGrey : y >= 29 - gauge.filled ? kBlue : kMidGrey);
			}
	}
}

void drawContainerButton(const DsiContainerButton& button)
{
	if (button.w == 0)
		return;
	const int x = button.x, y = button.y, w = button.w, h = button.h;
	fill(x, y, w, h, button.enabled ? kMidGrey : kDarkGrey);
	frame(x, y, w, h, kBlack);
	if (button.enabled)
	{
		fill(x + 1, y + 1, w - 2, 1, kLightGrey);
		fill(x + 1, y + 1, 1, h - 2, kLightGrey);
		fill(x + 1, y + h - 2, w - 2, 1, kDarkGrey);
		fill(x + w - 2, y + 1, 1, h - 2, kDarkGrey);
	}
	if (button.text[0] && g_fontReady)
	{
		const int textX = x + (w - textWidth(button.text)) / 2, textY = y + (h - 8) / 2;
		if (button.enabled)
			drawText(textX, textY, button.text, kWhite);
		else
			drawGlyphs(textX, textY, button.text, kMidGrey);
	}
}

// A slot's rim: sunk into the panel, or picked out when the cursor is on it.
void drawSlotRim(int x, int y, bool selected)
{
	if (selected)
	{
		frame(x - 1, y - 1, 18, 18, kYellow);
		return;
	}
	fill(x - 1, y - 1, 18, 1, kDarkGrey);
	fill(x - 1, y - 1, 1, 18, kDarkGrey);
	fill(x, y + 16, 17, 1, kWhite);
	fill(x + 16, y, 1, 17, kWhite);
}

void drawContainerSlot(int x, int y, const DsiHudSlot& slot, bool selected, const IconBatch::Job* icon)
{
	drawSlotRim(x, y, selected);
	// Darker than the game's own slots: at this size iron and stone would
	// not stand out from theirs.
	fill(x, y, 16, 16, kWell);
	if (!icon)
		return;
	drawIcon(*icon, x, y, 16);
	if (slot.kind == 3)
		return;
	if (slot.bar >= 0)
	{
		fill(x + 2, y + 13, 13, 2, kBlack);
		fill(x + 2, y + 13, slot.bar, 1, slot.bar > 6 ? kGreen : slot.bar > 3 ? kYellow : kRed);
	}
	drawCount(x + 17, y + 17, slot.count);
}

void drawPanel(const DsiContainerState& state)
{
	const int x = state.panelX, y = state.panelY, w = state.panelW, h = state.panelH;
	fill(x, y, w, h, kLightGrey);
	frame(x, y, w, h, kBlack);
	fill(x + 1, y + 1, w - 2, 1, kWhite);
	fill(x + 1, y + 1, 1, h - 2, kWhite);
	fill(x + 1, y + h - 2, w - 2, 1, kMidGrey);
	fill(x + w - 2, y + 1, 1, h - 2, kMidGrey);
	if (g_fontReady)
		for (const DsiContainerLabel& label : state.labels)
			if (label.text[0])
				drawGlyphs(label.x, label.y, label.text, kDarkGrey);
}

void flushContainer()
{
	const DsiContainerState& now = g_wantedContainer;
	DsiContainerState& was = g_shownContainer;
	if (!g_fontReady && now.fontTexture > 0)
		loadFont(now.fontTexture);

	// The panel is drawn once; a different container, or the font arriving
	// for its labels, starts over.
	static bool labelled = false;
	const std::size_t layoutBytes = offsetof(DsiContainerState, terrainTexture);
	if (was.slotCount == 0 || std::memcmp(&now, &was, layoutBytes) != 0 ||
		std::memcmp(now.labels, was.labels, sizeof(now.labels)) != 0 || labelled != g_fontReady)
	{
		clearScreen();
		drawPanel(now);
		labelled = g_fontReady;
		std::memcpy(&was, &now, layoutBytes);
		std::memcpy(was.labels, now.labels, sizeof(now.labels));
		for (int i = 0; i < kDsiContainerMaxSlots; ++i)
		{
			was.slots[i] = now.slots[i]; // where it is, for touches
			was.slots[i].pad = kNotDrawn;
		}
		was.held.pad = kNotDrawn;
		was.name[0] = 1;
		std::memset(was.buttons, 0xFF, sizeof(was.buttons));
	}

	if (now.nameY != 0 && std::memcmp(now.name, was.name, sizeof(now.name)) != 0)
		drawName(now.nameY, now.name);
	std::memcpy(was.name, now.name, sizeof(now.name));
	for (int i = 0; i < 2; ++i)
		if (std::memcmp(&now.gauges[i], &was.gauges[i], sizeof(DsiContainerGauge)) != 0)
		{
			drawGauge(now.gauges[i]);
			was.gauges[i] = now.gauges[i];
		}

	for (int i = 0; i < kDsiContainerButtons; ++i)
		if (std::memcmp(&now.buttons[i], &was.buttons[i], sizeof(DsiContainerButton)) != 0)
		{
			drawContainerButton(now.buttons[i]);
			was.buttons[i] = now.buttons[i];
		}

	// Tag: the slot's index, or slotCount for the stack being carried.
	// Not on the stack (3.5 KB): see platform/StaticLocal.h. The HUD and the
	// container screen are never drawn in the same flush, so they share it.
	StaticLocal<IconBatch, IconBatch> batchHolder;
	IconBatch& batch = batchHolder.get();
	for (int i = 0; i <= now.slotCount; ++i)
	{
		const bool held = i == now.slotCount;
		const DsiHudSlot& item = held ? now.held : now.slots[i].item;
		DsiHudSlot& shown = held ? was.held : was.slots[i].item;
		const int x = held ? now.heldX : now.slots[i].x;
		const int y = held ? now.heldY : now.slots[i].y;
		const bool selected = !held && now.slots[i].selected;
		const bool drawn = held ? shown.pad != kNotDrawn : was.slots[i].pad != kNotDrawn;
		if (drawn && std::memcmp(&item, &shown, sizeof(DsiHudSlot)) == 0)
		{
			if (!held && was.slots[i].selected != now.slots[i].selected)
			{
				drawSlotRim(x, y, selected);
				was.slots[i].selected = now.slots[i].selected;
			}
			continue;
		}
		const IconBatch::Result result = item.kind == 0 ? IconBatch::kNever
			: batch.add(item, now.terrainTexture, now.itemsTexture, i);
		if (result == IconBatch::kLater)
		{
			// Until its turn comes it keeps what it showed, or on a fresh
			// panel an empty slot.
			if (!drawn)
			{
				drawContainerSlot(x, y, item, selected, nullptr);
				std::memset(&shown, 0, sizeof(shown));
				if (!held)
					was.slots[i].pad = 0;
			}
			if (!held && was.slots[i].selected != now.slots[i].selected)
			{
				drawSlotRim(x, y, selected);
				was.slots[i].selected = now.slots[i].selected;
			}
			continue;
		}
		if (result == IconBatch::kNever)
		{
			drawContainerSlot(x, y, item, selected, nullptr);
			if (held)
				was.held = now.held;
			else
				was.slots[i] = now.slots[i];
		}
	}
	for (int i = 0; i < batch.count; ++i)
	{
		const int index = batch.jobs[i].tag;
		if (index == now.slotCount)
		{
			drawContainerSlot(now.heldX, now.heldY, now.held, false, &batch.jobs[i]);
			was.held = now.held;
			continue;
		}
		const DsiContainerSlot& slot = now.slots[index];
		drawContainerSlot(slot.x, slot.y, slot.item, slot.selected, &batch.jobs[i]);
		was.slots[index] = slot;
	}
	noteIconProgress(batch);
}
}

void dsiBottomHudSetState(const DsiHudState& state)
{
	g_wantedHud = state;
	g_hudIsFresh = true;
}

DsiContainerState& dsiBottomContainerBegin()
{
	std::memset(&g_wantedContainer, 0, sizeof(g_wantedContainer));
	g_containerIsFresh = true;
	return g_wantedContainer;
}

void dsiBottomHudFlush()
{
	if (!g_ready)
		initScreen();
	// Nothing described since the last flush: the game is drawing neither a
	// world nor a screen (loading), so the screen is blank.
	const bool menuIsFresh = dsiMenuTakeFrame();
	const Showing wanted = g_containerIsFresh && g_wantedContainer.slotCount > 0 ? Showing::Container
		: menuIsFresh ? Showing::Menu : g_hudIsFresh && g_wantedHud.active ? Showing::Hud : Showing::Nothing;
	g_hudIsFresh = false;
	g_containerIsFresh = false;

	// After a long time the palette can fill up with colours of icons that are
	// no longer shown. Starting the picture over hands them back. A menu does
	// that whenever it is another screen's turn, or when most of it changes
	// anyway.
	static const void* menuScreen = nullptr;
	bool paletteWornOut = g_paletteUsed == 256 && g_iconsSincePaletteReset > 400;
	if (wanted == Showing::Menu)
	{
		paletteWornOut = dsiMenuScreen() != menuScreen || (g_paletteUsed == 256 && dsiMenuDirtySixteenths() >= 12);
		menuScreen = dsiMenuScreen();
	}
	if (wanted != g_showing || paletteWornOut)
	{
		clearScreen();
		g_showing = wanted;
		g_touchedSlot = g_touchedContainerSlot = g_touchedContainerButton = -1;
	}
	if (g_showing == Showing::Hud)
		flushHud();
	else if (g_showing == Showing::Container)
		flushContainer();
	else if (g_showing == Showing::Menu)
		dsiMenuFlush();
}

bool dsiBottomHudTouchDown(int x, int y)
{
	if (g_showing != Showing::Hud || y < kDsiHudHotbarTop || y >= kDsiHudHotbarTop + kDsiHudSlotSize)
		return false;
	const int slot = (x - kDsiHudHotbarLeft) / kDsiHudSlotSize;
	if (x < kDsiHudHotbarLeft || slot > 8)
		return false;
	g_touchedSlot = slot;
	return true;
}

int dsiBottomHudTakeSelectedSlot()
{
	const int slot = g_touchedSlot;
	g_touchedSlot = -1;
	return slot;
}

void dsiBottomContainerTouchDown(int x, int y)
{
	if (g_showing != Showing::Container)
		return;
	const DsiContainerState& shown = g_shownContainer;
	for (int i = 0; i < kDsiContainerButtons; ++i)
	{
		const DsiContainerButton& button = shown.buttons[i];
		if (button.w != 0 && button.w != 0xFF && button.enabled == 1 && x >= button.x && x < button.x + button.w &&
			y >= button.y && y < button.y + button.h)
		{
			g_touchedContainerButton = i;
			return;
		}
	}
	for (int i = 0; i < shown.slotCount; ++i)
	{
		const DsiContainerSlot& slot = shown.slots[i];
		if (x >= slot.x - 1 && x < slot.x + 17 && y >= slot.y - 1 && y < slot.y + 17)
		{
			g_touchedContainerSlot = i;
			return;
		}
	}
}

int dsiBottomContainerTakeTouchedButton()
{
	const int button = g_touchedContainerButton;
	g_touchedContainerButton = -1;
	return button;
}

int dsiBottomContainerTakeTouchedSlot()
{
	const int slot = g_touchedContainerSlot;
	g_touchedContainerSlot = -1;
	return slot;
}

#endif // DSI_PLATFORM

#pragma once

// The bottom screen's picture (see BottomScreenHud.cpp) and what draws into it:
// shared by the HUD and container screens (BottomScreenHud.cpp) and the menus
// (BottomScreenMenu.cpp).

#include <nds.h>

#include <cstdint>

namespace dsisurface
{
// The colours the HUD itself is drawn in. The rest of the palette is handed
// out to whatever colours icons and menus turn out to need, see colourIndex().
enum Colour : int
{
	kSlotFill = 0, kBackground, kBlack, kDarkGrey, kMidGrey, kLightGrey, kWhite,
	kRed, kDarkRed, kPink, kBrown, kDarkBrown, kYellow, kGreen, kDarkGreen, kBlue,
	kOrange, kWell, kFixedColours,
};

// A byte a pixel, two to a 16-bit cell: video memory ignores single-byte
// writes, so a pixel is put in through the cell it shares.
inline void plot(int x, int y, int colour)
{
	if (static_cast<unsigned>(x) >= 256u || static_cast<unsigned>(y) >= 192u)
		return;
	std::uint16_t* cell = BG_GFX_SUB + y * 128 + (x >> 1);
	const int shift = (x & 1) * 8;
	*cell = static_cast<std::uint16_t>((*cell & ~(0xFF << shift)) | (colour << shift));
}

// The colour index at a pixel that is on the screen.
inline int pixelAt(int x, int y)
{
	return (BG_GFX_SUB[y * 128 + (x >> 1)] >> ((x & 1) * 8)) & 0xFF;
}

inline int red(std::uint16_t c) { return c & 31; }
inline int green(std::uint16_t c) { return (c >> 5) & 31; }
inline int blue(std::uint16_t c) { return (c >> 10) & 31; }

void fill(int x, int y, int w, int h, int colour);
void frame(int x, int y, int w, int h, int colour);

// The palette index showing `colour` (15-bit), handing out a new entry for it
// if there is one left and the nearest there is if not.
int colourIndex(std::uint16_t colour);
void resetPalette();
extern int g_paletteUsed;
extern int g_iconsSincePaletteReset;

extern std::uint8_t g_glyphs[256][8]; // a row a byte, bit 0 the leftmost pixel
extern std::uint8_t g_glyphWidth[256];
extern bool g_fontReady;
void loadFont(int texture);
int textWidth(const char* text);
void drawGlyphs(int x, int y, const char* text, int colour);
void drawText(int x, int y, const char* text, int colour);
}

// See BottomScreenMenu.h.
#ifdef DSI_PLATFORM

#include "dsi/minecraft/BottomScreenMenu.h"
#include "dsi/minecraft/BottomScreenSurface.h"
#include "dsi/DsiEarlyInit.h"
#include "platform/Log.h"
#include "platform/RenderAPI.h"

#include <nds.h>

#include <cmath>
#include <cstring>

bool g_dsiMenuSession = false;
bool g_dsiMenuCapturing = false;

namespace
{
using namespace dsisurface;

// ---- the list ------------------------------------------------------------------

// A command is a run of 16-bit words. The low bits of the first say which:
//   glyph  kind | code << 8, x, y, colour                       a font cell, 8x8
//   fill   kind, x0, y0, x1, y1, colour at the top, at the bottom,
//          alpha at the top | at the bottom << 8
//   image  kind | alpha << 3 | texture << 8, x0, y0, x1, y1, colour,
//          u0, v0, u1, v1                                       eighths of a texel
// Colours are 15-bit, alpha is 0..31, positions are screen pixels and may lie
// outside the screen. An image's texture is an index into g_frameTextures, or
// kFontSlot for text that is not the font's own size.
enum : int { kGlyph = 1, kFill = 2, kImage = 3, kKindMask = 3, kSkip = 4 };
constexpr int kCommandWords[4] = {0, 4, 8, 10};
constexpr int kFontSlot = 255;

// The list lives in video memory nothing else uses (see "texture memory kept
// at hand" below), not in main memory: 12 KB there is a chunk section's mesh.
constexpr int kListWords = 6144; // 12 KB: about 1500 letters
std::uint16_t* const g_list = reinterpret_cast<std::uint16_t*>(0x06400000 + 20480);
bool g_listMapped = false; // dsiMenuInit() has put memory there
int g_listUsed = 0;
bool g_listFull = false;

// Where the images that are not text are in the list: the flush goes to these
// first, while texture memory can still be read.
std::uint16_t g_imageAt[192];
int g_imageCount = 0;

struct FrameTexture
{
	std::int16_t id, width, height;
};
FrameTexture g_frameTextures[32];
int g_frameTextureCount = 0;

// The screen in tiles of 16 pixels. A tile's number is made from every
// command that touches it, in order: where it differs from the number of what
// is shown, the tile is drawn again.
constexpr int kTilesAcross = 16, kTilesDown = 12, kTiles = kTilesAcross * kTilesDown;
std::uint32_t g_tileWanted[kTiles];
std::uint32_t g_tileShown[kTiles];

bool g_haveFrame = false;
const void* g_screen = nullptr;
int g_fontTexture = 0;

// ---- the matrix ----------------------------------------------------------------

// The model-view matrix as far as a menu uses it: x' = a x + c y + tx,
// y' = b x + d y + ty. a..d are 16.16, tx and ty 24.8. `flat` goes when
// something turns it out of the screen's plane.
struct Matrix
{
	std::int32_t a, b, c, d, tx, ty;
	bool flat;
};
constexpr int kMatrixDepth = 16;
Matrix g_matrix[kMatrixDepth];
int g_matrixTop = 0;
int g_matrixTooDeep = 0;

// The float as fixed point with `fraction` bits, without the soft-float library.
inline std::int32_t toFixed(float value, int fraction)
{
	std::uint32_t bits;
	std::memcpy(&bits, &value, sizeof(bits));
	const int exponent = static_cast<int>((bits >> 23) & 255);
	if (exponent == 0)
		return 0;
	const int shift = exponent - 150 + fraction;
	const std::uint32_t mantissa = (bits & 0x7FFFFFu) | 0x800000u;
	std::int32_t result;
	if (shift >= 0)
		result = shift > 6 ? 0x7FFFFFFF : static_cast<std::int32_t>(mantissa << shift);
	else
		result = shift < -31 ? 0 : static_cast<std::int32_t>(mantissa >> -shift);
	return (bits >> 31) ? -result : result;
}

inline std::int32_t mul16(std::int32_t a, std::int32_t b)
{
	return static_cast<std::int32_t>((static_cast<std::int64_t>(a) * b) >> 16);
}

// ---- writing a command down ----------------------------------------------------

void put(const std::uint16_t* words, int count, int x0, int y0, int x1, int y1, std::uint32_t textureId)
{
	if (!g_listMapped)
		return;
	if (g_listUsed + count > kListWords)
	{
		g_listFull = true;
		return;
	}
	std::uint32_t hash = 2166136261u ^ textureId;
	for (int i = 0; i < count; ++i)
	{
		g_list[g_listUsed + i] = words[i];
		hash = (hash ^ words[i]) * 16777619u;
	}
	g_listUsed += count;

	if (x0 < 0) x0 = 0;
	if (y0 < 0) y0 = 0;
	if (x1 > 256) x1 = 256;
	if (y1 > 192) y1 = 192;
	for (int ty = y0 >> 4; ty <= (y1 - 1) >> 4; ++ty)
		for (int tx = x0 >> 4; tx <= (x1 - 1) >> 4; ++tx)
		{
			std::uint32_t& tile = g_tileWanted[ty * kTilesAcross + tx];
			tile = (tile ^ hash) * 16777619u + 0x9E37u;
		}
}

int frameTextureSlot(int id, int width, int height)
{
	for (int i = 0; i < g_frameTextureCount; ++i)
		if (g_frameTextures[i].id == id)
			return i;
	if (g_frameTextureCount == static_cast<int>(sizeof(g_frameTextures) / sizeof(g_frameTextures[0])))
		return -1;
	g_frameTextures[g_frameTextureCount] = {static_cast<std::int16_t>(id), static_cast<std::int16_t>(width),
		static_cast<std::int16_t>(height)};
	return g_frameTextureCount++;
}

inline std::uint16_t colour15(int r, int g, int b)
{
	return static_cast<std::uint16_t>((r >> 3) | ((g >> 3) << 5) | ((b >> 3) << 10));
}

inline std::int16_t clamp16(int value)
{
	return static_cast<std::int16_t>(value < -32768 ? -32768 : value > 32767 ? 32767 : value);
}

// ---- texture memory kept at hand -----------------------------------------------

// Texture memory can only be read in the first lines of vertical blank (see
// IconBatch in BottomScreenHud.cpp), and a menu shows the same pieces of the
// same textures frame after frame. The pieces are copied once into video
// memory nothing else uses -- banks F and G, 32 KB, mapped where the top
// screen's 2D engine would look for sprites it never shows -- and drawn from
// there; the list above has the last 12 KB of it. A
// screen fills in over a few frames the first time; after that its pieces are
// at hand.
//
// A piece is kept as it lies in texture memory: for a texture with a palette
// two texels to a word, as long as it is small enough; a larger one is thinned
// to every second, fourth... texel, a word each.
constexpr int kArenaWords = 10240; // 20 KB
std::uint16_t* const kArena = reinterpret_cast<std::uint16_t*>(0x06400000);
constexpr int kLargestPieceWords = 4096;
constexpr int kLargestThinnedTexels = 2048;

struct Piece
{
	std::int16_t texture;
	std::int16_t x, y, w, h; // texels of the texture it covers
	std::uint8_t thinning;   // a kept texel stands for 1 << thinning each way
	std::uint8_t packed;     // two palette indices to a word
	std::uint16_t at;        // words into the arena
};
Piece g_pieces[96];
int g_pieceCount = 0;
int g_arenaUsed = 0;
int g_flushes = 0;
int g_arenaEmptiedAt = -1000;
int g_flushesStarved = 0;

struct TexelRect
{
	int x, y, w, h;
	bool wrapX, wrapY;
};

// The texels an image command draws from.
TexelRect texelsOf(const std::uint16_t* command, const FrameTexture& texture)
{
	const int u0 = static_cast<std::int16_t>(command[6]), u1 = static_cast<std::int16_t>(command[8]);
	const int v0 = static_cast<std::int16_t>(command[7]), v1 = static_cast<std::int16_t>(command[9]);
	TexelRect rect;
	int left = (u0 < u1 ? u0 : u1) >> 3, right = ((u0 < u1 ? u1 : u0) + 7) >> 3;
	int top = (v0 < v1 ? v0 : v1) >> 3, bottom = ((v0 < v1 ? v1 : v0) + 7) >> 3;
	rect.wrapX = left < 0 || right > texture.width;
	rect.wrapY = top < 0 || bottom > texture.height;
	if (rect.wrapX)
	{
		left = 0;
		right = texture.width;
	}
	if (rect.wrapY)
	{
		top = 0;
		bottom = texture.height;
	}
	if (right <= left)
		right = left + 1;
	if (bottom <= top)
		bottom = top + 1;
	rect.x = left;
	rect.y = top;
	rect.w = right - left;
	rect.h = bottom - top;
	return rect;
}

const Piece* findPiece(int texture, const TexelRect& rect)
{
	for (int i = 0; i < g_pieceCount; ++i)
	{
		const Piece& piece = g_pieces[i];
		if (piece.texture == texture && piece.x <= rect.x && piece.y <= rect.y &&
			piece.x + piece.w >= rect.x + rect.w && piece.y + piece.h >= rect.y + rect.h)
			return &piece;
	}
	return nullptr;
}

enum class Load { Done, Later, NoRoom, Never };

Load loadPiece(int texture, const TexelRect& rect, bool nothingLoadedYet)
{
	int width = 0, height = 0, paletteCount = 0;
	bool paletted = false;
	const std::uint16_t* palette = nullptr;
	if (!dsiTextureInfo(texture, &width, &height, &paletted, &palette, &paletteCount))
		return Load::Never;

	Piece piece;
	piece.texture = static_cast<std::int16_t>(texture);
	piece.thinning = 0;
	piece.packed = paletted;
	int x = rect.x, y = rect.y, w = rect.w, h = rect.h;
	int words;
	if (paletted)
	{
		w += x & 1;
		x &= ~1;
		w += w & 1;
		words = (w >> 1) * h;
	}
	else
		words = w * h;
	if (words > kLargestPieceWords)
	{
		piece.packed = 0;
		do
		{
			++piece.thinning;
			const int step = 1 << piece.thinning;
			x = rect.x & ~(step - 1);
			y = rect.y & ~(step - 1);
			w = ((rect.x + rect.w + step - 1) & ~(step - 1)) - x;
			h = ((rect.y + rect.h + step - 1) & ~(step - 1)) - y;
			words = (w >> piece.thinning) * (h >> piece.thinning);
		}
		while (words > kLargestThinnedTexels);
	}
	if (x + w > width || y + h > height)
		return Load::Never;

	if (g_pieceCount == static_cast<int>(sizeof(g_pieces) / sizeof(g_pieces[0])) || g_arenaUsed + words > kArenaWords)
		return Load::NoRoom; // the caller empties the arena, if that can help

	// Reading starts only where it will also finish inside the window. A
	// frame that never arrives in time must not leave the menu without its
	// pictures: then one piece is read anyway, at the price of the wait for
	// the next vertical blank.
	const int line = REG_VCOUNT;
	const int lastLine = words > 1024 || piece.thinning != 0 ? 198 : 203;
	if ((line < 192 || line > lastLine) && !(nothingLoadedYet && g_flushesStarved >= 3))
		return Load::Later;

	if (!dsiReadTextureRaw(texture, x, y, w, h, piece.thinning, piece.packed != 0, kArena + g_arenaUsed))
		return Load::Never;
	piece.x = static_cast<std::int16_t>(x);
	piece.y = static_cast<std::int16_t>(y);
	piece.w = static_cast<std::int16_t>(w);
	piece.h = static_cast<std::int16_t>(h);
	piece.at = static_cast<std::uint16_t>(g_arenaUsed);
	g_arenaUsed += words;
	g_pieces[g_pieceCount++] = piece;
	return Load::Done;
}

// ---- drawing a command ---------------------------------------------------------

struct Clip
{
	int x0, y0, x1, y1;
};

inline std::uint16_t blend(std::uint16_t over, std::uint16_t under, int alpha31)
{
	const int keep = 31 - alpha31;
	const int r = (red(over) * alpha31 + red(under) * keep) / 31;
	const int g = (green(over) * alpha31 + green(under) * keep) / 31;
	const int b = (blue(over) * alpha31 + blue(under) * keep) / 31;
	return static_cast<std::uint16_t>(r | (g << 5) | (b << 10));
}

inline std::uint16_t modulate(std::uint16_t texel, std::uint16_t tint)
{
	if ((tint & 0x7FFF) == 0x7FFF)
		return texel & 0x7FFF;
	const int r = red(texel) * red(tint) / 31;
	const int g = green(texel) * green(tint) / 31;
	const int b = blue(texel) * blue(tint) / 31;
	return static_cast<std::uint16_t>(r | (g << 5) | (b << 10));
}

// A pixel of `colour` at `alpha31` over whatever is there.
inline void plotBlended(int x, int y, std::uint16_t colour, int alpha31)
{
	plot(x, y, colourIndex(blend(colour, BG_PALETTE_SUB[pixelAt(x, y)], alpha31)));
}

void drawGlyph(const std::uint16_t* command, const Clip& clip)
{
	if (!g_fontReady)
		return;
	const std::uint8_t* glyph = g_glyphs[command[0] >> 8];
	const int x = static_cast<std::int16_t>(command[1]), y = static_cast<std::int16_t>(command[2]);
	const int colour = colourIndex(command[3]);
	for (int row = clip.y0; row < clip.y1; ++row)
	{
		const unsigned bits = glyph[row - y];
		if (bits == 0)
			continue;
		for (int col = clip.x0; col < clip.x1; ++col)
			if (bits & (1u << (col - x)))
				plot(col, row, colour);
	}
}

void drawFill(const std::uint16_t* command, const Clip& clip)
{
	const int y0 = static_cast<std::int16_t>(command[2]), y1 = static_cast<std::int16_t>(command[4]);
	const std::uint16_t top = command[5], bottom = command[6];
	const int alphaTop = command[7] & 255, alphaBottom = command[7] >> 8;
	const bool even = top == bottom && alphaTop == alphaBottom;
	if (even && alphaTop >= 31)
	{
		fill(clip.x0, clip.y0, clip.x1 - clip.x0, clip.y1 - clip.y0, colourIndex(top));
		return;
	}
	const int height = y1 - y0;
	for (int row = clip.y0; row < clip.y1; ++row)
	{
		// How far down the rectangle the middle of this row is, in 256ths.
		const int along = even ? 0 : ((row - y0) * 2 + 1) * 128 / height;
		const int alpha = alphaTop + (alphaBottom - alphaTop) * along / 256;
		if (alpha <= 0)
			continue;
		std::uint16_t colour = top;
		if (top != bottom)
			colour = static_cast<std::uint16_t>((red(top) + (red(bottom) - red(top)) * along / 256) |
				((green(top) + (green(bottom) - green(top)) * along / 256) << 5) |
				((blue(top) + (blue(bottom) - blue(top)) * along / 256) << 10));
		if (alpha >= 31)
		{
			fill(clip.x0, row, clip.x1 - clip.x0, 1, colourIndex(colour));
			continue;
		}
		// Most of a row lies over one colour: what that turns into is worked
		// out once.
		int under = -1, result = 0;
		for (int col = clip.x0; col < clip.x1; ++col)
		{
			const int now = pixelAt(col, row);
			if (now != under)
			{
				under = now;
				result = colourIndex(blend(colour, BG_PALETTE_SUB[now], alpha));
			}
			plot(col, row, result);
		}
	}
}

void drawImage(const std::uint16_t* command, const Clip& clip)
{
	const int slot = command[0] >> 8;
	const int alpha = (command[0] >> 3) & 31;
	if (alpha == 0)
		return;
	const int x0 = static_cast<std::int16_t>(command[1]), y0 = static_cast<std::int16_t>(command[2]);
	const int x1 = static_cast<std::int16_t>(command[3]), y1 = static_cast<std::int16_t>(command[4]);
	const std::uint16_t tint = command[5];
	const int u0 = static_cast<std::int16_t>(command[6]), v0 = static_cast<std::int16_t>(command[7]);
	const int u1 = static_cast<std::int16_t>(command[8]), v1 = static_cast<std::int16_t>(command[9]);
	// Texels in 16.16, sampled at the middle of each pixel.
	const int stepU = ((u1 - u0) << 13) / (x1 - x0);
	const int stepV = ((v1 - v0) << 13) / (y1 - y0);
	const int firstU = (u0 << 13) + stepU / 2 + stepU * (clip.x0 - x0);
	int v = (v0 << 13) + stepV / 2 + stepV * (clip.y0 - y0);

	if (slot == kFontSlot)
	{
		if (!g_fontReady)
			return;
		const int colour = colourIndex(tint);
		for (int row = clip.y0; row < clip.y1; ++row, v += stepV)
		{
			const int ty = (v >> 16) & 127;
			int u = firstU;
			for (int col = clip.x0; col < clip.x1; ++col, u += stepU)
			{
				const int tx = (u >> 16) & 127;
				if (!(g_glyphs[(ty >> 3) * 16 + (tx >> 3)][ty & 7] & (1u << (tx & 7))))
					continue;
				if (alpha >= 31)
					plot(col, row, colour);
				else
					plotBlended(col, row, tint, alpha);
			}
		}
		return;
	}

	const FrameTexture& texture = g_frameTextures[slot];
	const TexelRect rect = texelsOf(command, texture);
	const Piece* piece = findPiece(texture.id, rect);
	int paletteCount = 0;
	bool paletted = false;
	const std::uint16_t* palette = nullptr;
	if (!piece || !dsiTextureInfo(texture.id, nullptr, nullptr, &paletted, &palette, &paletteCount))
		return;
	const std::uint16_t* texels = kArena + piece->at;
	const int thinning = piece->thinning;
	const int keptAcross = piece->packed ? piece->w >> 1 : piece->w >> thinning;

	// What a palette index turns into on this screen, worked out on first use.
	std::uint8_t known[256];
	std::uint32_t isKnown[8] = {};

	for (int row = clip.y0; row < clip.y1; ++row, v += stepV)
	{
		int ty = v >> 16;
		if (rect.wrapY)
			ty = ((ty % texture.height) + texture.height) % texture.height;
		else
			ty = ty < rect.y ? rect.y : ty >= rect.y + rect.h ? rect.y + rect.h - 1 : ty;
		const std::uint16_t* line = texels + ((ty - piece->y) >> thinning) * keptAcross;
		int u = firstU;
		for (int col = clip.x0; col < clip.x1; ++col, u += stepU)
		{
			int tx = u >> 16;
			if (rect.wrapX)
				tx = ((tx % texture.width) + texture.width) % texture.width;
			else
				tx = tx < rect.x ? rect.x : tx >= rect.x + rect.w ? rect.x + rect.w - 1 : tx;
			const int from = tx - piece->x;
			if (paletted)
			{
				const unsigned index = piece->packed ? (line[from >> 1] >> ((from & 1) * 8)) & 0xFF
					: line[from >> thinning] & 0xFF;
				if (index == 0 || static_cast<int>(index) >= paletteCount)
					continue;
				if (alpha < 31)
				{
					plotBlended(col, row, modulate(palette[index], tint), alpha);
					continue;
				}
				if (!(isKnown[index >> 5] & (1u << (index & 31))))
				{
					isKnown[index >> 5] |= 1u << (index & 31);
					known[index] = static_cast<std::uint8_t>(colourIndex(modulate(palette[index], tint)));
				}
				plot(col, row, known[index]);
			}
			else
			{
				const std::uint16_t texel = line[from >> thinning];
				if (!(texel & 0x8000))
					continue;
				if (alpha < 31)
					plotBlended(col, row, modulate(texel, tint), alpha);
				else
					plot(col, row, colourIndex(modulate(texel, tint)));
			}
		}
	}
}

// The command's rectangle, cut to the screen. False if none of it is on it.
bool screenRect(const std::uint16_t* command, Clip& rect)
{
	const int kind = command[0] & kKindMask;
	rect.x0 = static_cast<std::int16_t>(command[1]);
	rect.y0 = static_cast<std::int16_t>(command[2]);
	rect.x1 = kind == kGlyph ? rect.x0 + 8 : static_cast<std::int16_t>(command[3]);
	rect.y1 = kind == kGlyph ? rect.y0 + 8 : static_cast<std::int16_t>(command[4]);
	if (rect.x0 < 0) rect.x0 = 0;
	if (rect.y0 < 0) rect.y0 = 0;
	if (rect.x1 > 256) rect.x1 = 256;
	if (rect.y1 > 192) rect.y1 = 192;
	return rect.x0 < rect.x1 && rect.y0 < rect.y1;
}
}

// ---- the game ------------------------------------------------------------------

void dsiMenuCaptureBegin(const void* screen, int fontTexture)
{
	g_listUsed = 0;
	g_imageCount = 0;
	g_frameTextureCount = 0;
	std::memset(g_tileWanted, 0, sizeof(g_tileWanted));
	g_matrixTop = 0;
	g_matrixTooDeep = 0;
	g_matrix[0] = {1 << 16, 0, 0, 1 << 16, 0, 0, true};
	g_screen = screen;
	g_fontTexture = fontTexture;
	g_dsiMenuSession = true;
	g_dsiMenuCapturing = true;
}

void dsiMenuCaptureEnd()
{
	if (g_listFull)
	{
		static bool told = false;
		if (!told)
			MC_LOG_INFO("dsi", "bottom-screen menu: more drawn than the list holds, the rest is left out\n");
		told = true;
		g_listFull = false;
	}
	g_dsiMenuSession = false;
	g_dsiMenuCapturing = false;
	g_haveFrame = g_listUsed > 0;
}

DsiMenuCapturePause::DsiMenuCapturePause()
	: wasCapturing(g_dsiMenuCapturing)
{
	g_dsiMenuCapturing = false;
}

DsiMenuCapturePause::~DsiMenuCapturePause()
{
	g_dsiMenuCapturing = wasCapturing;
}

// ---- the render backend --------------------------------------------------------

void dsiMenuCaptureMatrix(DsiMenuMatrixOp op, float x, float y, float z, float angle)
{
	Matrix& m = g_matrix[g_matrixTop];
	switch (op)
	{
		case DsiMenuMatrixOp::Push:
			if (g_matrixTop + 1 < kMatrixDepth)
			{
				g_matrix[g_matrixTop + 1] = m;
				++g_matrixTop;
			}
			else
				++g_matrixTooDeep;
			break;
		case DsiMenuMatrixOp::Pop:
			if (g_matrixTooDeep > 0)
				--g_matrixTooDeep;
			else if (g_matrixTop > 0)
				--g_matrixTop;
			break;
		case DsiMenuMatrixOp::Identity:
			m = {1 << 16, 0, 0, 1 << 16, 0, 0, true};
			break;
		case DsiMenuMatrixOp::Translate:
		{
			const std::int32_t dx = toFixed(x, 8), dy = toFixed(y, 8);
			m.tx += mul16(m.a, dx) + mul16(m.c, dy);
			m.ty += mul16(m.b, dx) + mul16(m.d, dy);
			break;
		}
		case DsiMenuMatrixOp::Scale:
		{
			const std::int32_t sx = toFixed(x, 16), sy = toFixed(y, 16);
			m.a = mul16(m.a, sx);
			m.b = mul16(m.b, sx);
			m.c = mul16(m.c, sy);
			m.d = mul16(m.d, sy);
			break;
		}
		case DsiMenuMatrixOp::Rotate:
		{
			if (angle == 0.0f)
				break;
			if (x != 0.0f || y != 0.0f || z == 0.0f)
			{
				m.flat = false; // turned out of the screen: nothing a 2D picture can show
				break;
			}
			const float radians = (z < 0.0f ? -angle : angle) * 0.017453292f;
			const std::int32_t cs = toFixed(std::cos(radians), 16), sn = toFixed(std::sin(radians), 16);
			const Matrix was = m;
			m.a = mul16(was.a, cs) + mul16(was.c, sn);
			m.b = mul16(was.b, cs) + mul16(was.d, sn);
			m.c = mul16(was.c, cs) - mul16(was.a, sn);
			m.d = mul16(was.d, cs) - mul16(was.b, sn);
			break;
		}
	}
}

void dsiMenuCaptureMesh(const RenderInterleavedMesh& mesh, int texture, int textureWidth, int textureHeight,
	std::uint32_t rgb, int alpha31)
{
	const Matrix& m = g_matrix[g_matrixTop];
	if (!m.flat || mesh.primitive != RenderPrimitive::Quads || mesh.positionShort || !mesh.data)
		return;
	const bool textured = texture > 0 && mesh.hasTexture && textureWidth > 0 && textureHeight > 0;
	const std::uint8_t* base = static_cast<const std::uint8_t*>(mesh.data) + static_cast<std::size_t>(mesh.first) * mesh.stride;
	const std::uint16_t plain = colour15((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
	constexpr int kSlack = 64; // a quarter of a pixel

	for (int first = 0; first + 4 <= mesh.count; first += 4)
	{
		const std::uint8_t* quad = base + static_cast<std::size_t>(first) * mesh.stride;
		int px[4], py[4];
		int left = 0, right = 0, top = 0, bottom = 0; // which corner has the least x, the most x...
		for (int i = 0; i < 4; ++i)
		{
			float position[2];
			std::memcpy(position, quad + i * mesh.stride, sizeof(position));
			const std::int32_t x = toFixed(position[0], 8), y = toFixed(position[1], 8);
			px[i] = mul16(m.a, x) + mul16(m.c, y) + m.tx;
			py[i] = mul16(m.b, x) + mul16(m.d, y) + m.ty;
			if (px[i] < px[left]) left = i;
			if (px[i] > px[right]) right = i;
			if (py[i] < py[top]) top = i;
			if (py[i] > py[bottom]) bottom = i;
		}
		// Only an upright rectangle: every corner on a side both ways.
		bool upright = true;
		for (int i = 0; i < 4; ++i)
			if ((px[i] - px[left] > kSlack && px[right] - px[i] > kSlack) ||
				(py[i] - py[top] > kSlack && py[bottom] - py[i] > kSlack))
				upright = false;
		if (!upright)
			continue;
		const int x0 = (px[left] + 128) >> 8, x1 = (px[right] + 128) >> 8;
		const int y0 = (py[top] + 128) >> 8, y1 = (py[bottom] + 128) >> 8;
		if (x1 <= x0 || y1 <= y0 || x1 <= 0 || y1 <= 0 || x0 >= 256 || y0 >= 192)
			continue;

		std::uint16_t colourTop = plain, colourBottom = plain;
		int alphaTop = alpha31, alphaBottom = alpha31;
		if (mesh.hasColor)
		{
			std::uint8_t rgba[4];
			std::memcpy(rgba, quad + top * mesh.stride + mesh.colorOffset, sizeof(rgba));
			colourTop = colour15(rgba[0], rgba[1], rgba[2]);
			alphaTop = (rgba[3] * 31 + 127) / 255;
			std::memcpy(rgba, quad + bottom * mesh.stride + mesh.colorOffset, sizeof(rgba));
			colourBottom = colour15(rgba[0], rgba[1], rgba[2]);
			alphaBottom = (rgba[3] * 31 + 127) / 255;
		}
		if (alphaTop == 0 && alphaBottom == 0)
			continue;

		std::uint16_t words[10];
		words[1] = static_cast<std::uint16_t>(clamp16(x0));
		words[2] = static_cast<std::uint16_t>(clamp16(y0));
		words[3] = static_cast<std::uint16_t>(clamp16(x1));
		words[4] = static_cast<std::uint16_t>(clamp16(y1));
		if (!textured)
		{
			words[0] = kFill;
			words[5] = colourTop;
			words[6] = colourBottom;
			words[7] = static_cast<std::uint16_t>(alphaTop | (alphaBottom << 8));
			put(words, kCommandWords[kFill], x0, y0, x1, y1, 0);
			continue;
		}

		// Texture coordinates in eighths of a texel.
		float uv[2];
		int u[4], v[4];
		for (int i = 0; i < 4; ++i)
		{
			std::memcpy(uv, quad + i * mesh.stride + mesh.texCoordOffset, sizeof(uv));
			u[i] = static_cast<int>((static_cast<std::int64_t>(toFixed(uv[0], 16)) * textureWidth) >> 13);
			v[i] = static_cast<int>((static_cast<std::int64_t>(toFixed(uv[1], 16)) * textureHeight) >> 13);
		}
		const int u0 = u[left], u1 = u[right], v0 = v[top], v1 = v[bottom];
		const int alpha = (alphaTop + alphaBottom) / 2;
		const std::uint16_t colour = colourTop == colourBottom ? colourTop
			: colour15(((colourTop & 31) + (colourBottom & 31)) * 4, (((colourTop >> 5) & 31) + ((colourBottom >> 5) & 31)) * 4,
				(((colourTop >> 10) & 31) + ((colourBottom >> 10) & 31)) * 4);
		const bool font = texture == g_fontTexture && textureWidth == 128 && textureHeight == 128;
		if (font && alpha >= 31 && x1 - x0 == 8 && y1 - y0 == 8 && u0 >= 0 && v0 >= 0 && (u0 & 63) == 0 && (v0 & 63) == 0 &&
			u1 - u0 > 56 && u1 - u0 <= 64 && v1 - v0 > 56 && v1 - v0 <= 64 && u0 < 1024 && v0 < 1024)
		{
			words[0] = static_cast<std::uint16_t>(kGlyph | (((v0 >> 6) * 16 + (u0 >> 6)) << 8));
			words[3] = colour;
			put(words, kCommandWords[kGlyph], x0, y0, x1, y1, 0);
			continue;
		}
		const int slot = font ? kFontSlot : frameTextureSlot(texture, textureWidth, textureHeight);
		if (slot < 0)
			continue;
		words[0] = static_cast<std::uint16_t>(kImage | (alpha << 3) | (slot << 8));
		words[5] = colour;
		words[6] = static_cast<std::uint16_t>(clamp16(u0));
		words[7] = static_cast<std::uint16_t>(clamp16(v0));
		words[8] = static_cast<std::uint16_t>(clamp16(u1));
		words[9] = static_cast<std::uint16_t>(clamp16(v1));
		if (!font && g_listUsed + kCommandWords[kImage] <= kListWords &&
			g_imageCount < static_cast<int>(sizeof(g_imageAt) / sizeof(g_imageAt[0])))
			g_imageAt[g_imageCount++] = static_cast<std::uint16_t>(g_listUsed);
		put(words, kCommandWords[kImage], x0, y0, x1, y1, font ? 0u : static_cast<std::uint32_t>(texture) * 2654435761u);
	}
}

void dsiMenuTextureChanged(int texture)
{
	bool had = false;
	for (int i = 0; i < g_pieceCount;)
	{
		if (g_pieces[i].texture != texture)
		{
			++i;
			continue;
		}
		g_pieces[i] = g_pieces[--g_pieceCount]; // its words stay taken until the arena is emptied
		had = true;
	}
	// What was drawn from it is drawn again.
	if (had)
		for (std::uint32_t& tile : g_tileShown)
			tile ^= 0x5bd1e995u;
}

// ---- the bottom screen ---------------------------------------------------------

bool dsiMenuTakeFrame()
{
	const bool have = g_haveFrame;
	g_haveFrame = false;
	return have;
}

const void* dsiMenuScreen()
{
	return g_screen;
}

void dsiMenuInit()
{
	vramSetBankF(VRAM_F_MAIN_SPRITE_0x06400000);
	vramSetBankG(VRAM_G_MAIN_SPRITE_0x06404000);
	g_listMapped = true;
}

void dsiMenuForget()
{
	std::memset(g_tileShown, 0, sizeof(g_tileShown));
}

int dsiMenuDirtySixteenths()
{
	int dirty = 0;
	for (int i = 0; i < kTiles; ++i)
		dirty += g_tileWanted[i] != g_tileShown[i];
	return dirty * 16 / kTiles;
}

void dsiMenuFlush()
{
	++g_flushes;
	bool dirty[kTiles];
	bool any = false;
	for (int i = 0; i < kTiles; ++i)
		any |= dirty[i] = g_tileWanted[i] != g_tileShown[i];
	if (!any)
		return;

	// First the texture memory the dirty tiles need, while it can be read. A
	// tile waits for every picture on it: commands lie over one another, so
	// it cannot be drawn in parts.
	bool waiting[kTiles];
	bool loadedOne = false, leftForLater = false;
	for (int attempt = 0; attempt < 2; ++attempt)
	{
		std::memset(waiting, 0, sizeof(waiting));
		bool arenaFull = false;
		for (int i = 0; i < g_imageCount; ++i)
		{
			std::uint16_t* command = g_list + g_imageAt[i];
			Clip rect;
			if ((command[0] & kSkip) || !screenRect(command, rect))
				continue;
			bool wanted = false;
			for (int ty = rect.y0 >> 4; ty <= (rect.y1 - 1) >> 4 && !wanted; ++ty)
				for (int tx = rect.x0 >> 4; tx <= (rect.x1 - 1) >> 4; ++tx)
					wanted |= dirty[ty * kTilesAcross + tx];
			if (!wanted)
				continue;
			const FrameTexture& texture = g_frameTextures[command[0] >> 8];
			const TexelRect texels = texelsOf(command, texture);
			if (findPiece(texture.id, texels))
				continue;
			const Load result = loadPiece(texture.id, texels, !loadedOne);
			if (result == Load::Done)
			{
				loadedOne = true;
				continue;
			}
			if (result != Load::Later)
			{
				// No room: worth emptying the arena for, unless that was done
				// a moment ago -- then this screen simply shows more than the
				// arena holds, and goes without this picture.
				if (result == Load::NoRoom && attempt == 0 && g_flushes - g_arenaEmptiedAt > 30)
				{
					arenaFull = true;
					break;
				}
				command[0] |= kSkip;
				continue;
			}
			leftForLater = true;
			for (int ty = rect.y0 >> 4; ty <= (rect.y1 - 1) >> 4; ++ty)
				for (int tx = rect.x0 >> 4; tx <= (rect.x1 - 1) >> 4; ++tx)
					waiting[ty * kTilesAcross + tx] = true;
		}
		if (!arenaFull)
			break;
		g_pieceCount = 0;
		g_arenaUsed = 0;
		g_arenaEmptiedAt = g_flushes;
		loadedOne = leftForLater = false;
	}
	g_flushesStarved = leftForLater && !loadedOne ? g_flushesStarved + 1 : 0;

	// The font is read after the pictures: it is read once, and waits for as
	// many vertical blanks as it needs.
	if (!g_fontReady && g_fontTexture > 0)
		loadFont(g_fontTexture);

	bool draw[kTiles];
	for (int i = 0; i < kTiles; ++i)
	{
		draw[i] = dirty[i] && !waiting[i];
		if (draw[i])
			fill((i % kTilesAcross) * 16, (i / kTilesAcross) * 16, 16, 16, kBackground);
	}
	for (int at = 0; at < g_listUsed;)
	{
		const std::uint16_t* command = g_list + at;
		const int kind = command[0] & kKindMask;
		at += kCommandWords[kind];
		Clip rect;
		if (kind == 0)
			break;
		if ((command[0] & kSkip) || !screenRect(command, rect))
			continue;
		for (int ty = rect.y0 >> 4; ty <= (rect.y1 - 1) >> 4; ++ty)
		{
			const int lastTx = (rect.x1 - 1) >> 4;
			for (int tx = rect.x0 >> 4; tx <= lastTx; ++tx)
			{
				if (!draw[ty * kTilesAcross + tx])
					continue;
				int end = tx;
				while (end < lastTx && draw[ty * kTilesAcross + end + 1])
					++end;
				Clip clip;
				clip.x0 = rect.x0 > tx * 16 ? rect.x0 : tx * 16;
				clip.x1 = rect.x1 < (end + 1) * 16 ? rect.x1 : (end + 1) * 16;
				clip.y0 = rect.y0 > ty * 16 ? rect.y0 : ty * 16;
				clip.y1 = rect.y1 < (ty + 1) * 16 ? rect.y1 : (ty + 1) * 16;
				if (kind == kGlyph)
					drawGlyph(command, clip);
				else if (kind == kFill)
					drawFill(command, clip);
				else
					drawImage(command, clip);
				tx = end;
			}
		}
	}
	for (int i = 0; i < kTiles; ++i)
		if (draw[i])
			g_tileShown[i] = g_tileWanted[i];
}

#endif // DSI_PLATFORM

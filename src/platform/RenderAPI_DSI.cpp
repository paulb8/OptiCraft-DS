#ifdef DSI_PLATFORM

#include "platform/RenderAPI.h"
#include "platform/Log.h"
#include "dsi/minecraft/BottomScreenMenu.h"
#include "dsi/minecraft/DsiCapturedMeshRepack.h"
#include "dsi/DsiEarlyInit.h"

#include <nds.h>
#include <algorithm>
#include <climits>
#include <cstring>
#include <vector>

// -----------------------------------------------------------------------------
// DSi RenderAPI backend -- maps the shared GL-shaped platform/RenderAPI.h
// surface onto libnds's videoGL wrapper around the DS 3D engine.
// -----------------------------------------------------------------------------
// Confidence varies a lot across this file, and the comment on each section
// says which of these it is:
//
//   VERIFIED    -- matches a libnds function/macro read directly from
//                   blocksds/libnds source (nds/arm9/videoGL.h, nds/arm9/
//                   video.h). High confidence, but still UNTESTED: nothing in
//                   this port has run on real hardware/an emulator yet (see
//                   DsiEarlyMemory.cpp/DsiBringup.cpp for why -- this sandbox
//                   cannot reach the BlocksDS toolchain servers, only GitHub
//                   Actions can, and this file hasn't been through that build
//                   yet at the time it was written).
//   APPROXIMATED -- the DS 3D engine genuinely cannot do what desktop
//                   OpenGL/GX/GS do here (no generalised glBlendFunc, no
//                   multitexturing, a table-based fog model instead of a
//                   parametric one, a very different lighting model), so this
//                   is a deliberate, commented substitute, not an oversight.
//   ASSUMED      -- a specific behavior (like the lightmap's UV-to-index
//                   convention) inferred from how the shared engine calls
//                   this API rather than confirmed against its source line by
//                   line. Flagged so it's the first thing to check against a
//                   real screenshot once this can run.
//
// Scope cut relative to RenderAPI.h: the display-list/occlusion-query group
// (PLATFORM_PC only), the persistent-mesh group (PLATFORM_PERSISTENT_RENDER_
// MESH || PLATFORM_MODEL_PERSISTENT_MESH, both 0 for DSi -- see PlatformConfig.h),
// the native-terrain-pipeline function (PLATFORM_NATIVE_TERRAIN_PIPELINE,
// Wii-only) and renderApplyTextureQuality/renderReadPixelsRgb (both gated off
// for DSi too) are all compiled out by RenderAPI.h's own #if guards, so none
// of them are implemented here -- DSi uses the same captured/immediate mesh
// replay path PS2 uses instead of native persistent geometry.

namespace
{

// -----------------------------------------------------------------------------
// Poly format shadow state -- VERIFIED mechanism, APPROXIMATED mapping
// -----------------------------------------------------------------------------
// Unlike desktop GL/GX, the DS 3D engine has no per-feature enable toggles for
// culling, lighting or shading: they are all bits of one word set together by
// glPolyFmt(). Every setter below that touches one of these fields just
// updates the shadow and marks it dirty; applyPolyFormat() re-issues glPolyFmt
// lazily, right before the next draw call, so a burst of state changes costs
// one glPolyFmt() instead of one per call.
struct PolyFormatState
{
	RenderFace cullFace = RenderFace::Back;
	bool cullEnabled = false; // DS default: nothing is culled.
	bool light0 = false;
	bool light1 = false;
	RenderShadeModel shade = RenderShadeModel::Smooth;
	std::uint8_t alpha31 = 31; // POLY_ALPHA is 5 bits (0-31); 31 = opaque.
	bool fogEnabled = false;
	// APPROXIMATED: DS opaque polygons always write depth; there is no
	// general glDepthMask() equivalent. POLY_TRANS_SET_DEPTH only affects
	// TRANSLUCENT polygons (POLY_ALPHA < 31) writing depth, which is the
	// closest available control and matches Minecraft's actual use of
	// depth-mask-off (translucent water/glass/GUI overlays).
	bool depthMaskEnabled = true;
	// POLY_DEPTH_TEST_EQUAL vs. the hardware default POLY_DEPTH_TEST_LESS
	// (bit value 0 -- see renderDepthFunc() below for the real-hardware
	// evidence this corrects). false = hardware default (strictly less).
	bool depthTestEqual = false;
	bool dirty = true;
};

PolyFormatState g_poly;

void applyPolyFormatIfDirty()
{
	if (!g_poly.dirty)
		return;
	g_poly.dirty = false;

	u32 bits = POLY_ALPHA(g_poly.alpha31);
	// g_poly.shade is intentionally NOT translated into POLY_DECAL/POLY_MODULATION
	// here (an earlier version of this function did, believing POLY_DECAL was
	// "the closest DS shading mode to no interpolation"). That mapping was wrong
	// on two counts, and real-hardware evidence (reported: solid black boxes
	// behind every menu/dialog text glyph, and a general loss of PNG
	// transparency across the game) traced back to it:
	//   1. POLY_DECAL/POLY_MODULATION (POLYGON_ATTR bits 4-5, libnds's own
	//      comment literally calls the enum "shading" but it is the texture
	//      COMBINER mode -- how texture colour and vertex colour combine --
	//      not a Gouraud/flat vertex-colour-interpolation toggle. The DS 3D
	//      engine has no such toggle: vertex colours are always hardware-
	//      interpolated across a polygon, so there is nothing here for
	//      RenderShadeModel::Flat to correctly map onto.
	//   2. Decal mode's actual effect on a texture's "transparent" texels
	//      (alpha 0, e.g. GL_TEXTURE_COLOR0_TRANSPARENT's index 0, used by
	//      every paletted texture including font/default.png and font/
	//      alternate.png) is the opposite of transparent: in Decal mode, a
	//      texel with TexAlpha == 0 outputs FinalColor = VertexColor and
	//      FinalAlpha = VertexAlpha (the polygon's OWN alpha, opaque for
	//      ordinary text/UI draws) instead of Modulation mode's FinalAlpha =
	//      VertexAlpha * TexAlpha == 0. So every "transparent" pixel of a
	//      glyph's quad rendered fully OPAQUE, painted in whatever colour the
	//      draw's vertex colour happened to be -- for FontRenderer's drop-
	//      shadow pass that colour is near-black, which is exactly the
	//      reported "solid black box behind every character" (offset by the
	//      shadow pass's +1,+1 px, sized to each glyph's own quad). Gui::
	//      drawGradientRect (the menu/dialog darken overlay almost every
	//      screen draws before its own text/widgets) leaves shade set to
	//      Flat as its own post-draw state restore, so this was live for
	//      most GUI text and, by the same mechanism, for every other
	//      textured draw made while RenderGlobal.cpp/EntityRenderer.cpp/
	//      RenderHelper.cpp/TileEntityRendererPiston.cpp's own Flat/Smooth
	//      toggling left shade on Flat -- matching the broader "all PNG
	//      textures lack transparency" report too. Leaving this bit
	//      permanently unset (always POLY_MODULATION, value 0, the correct
	//      default for every textured draw in this engine) fixes both;
	//      renderShadeModel() below stays a real state setter (other
	//      platforms need it) but g_poly.shade no longer feeds glPolyFmt().
	if (g_poly.light0)
		bits |= POLY_FORMAT_LIGHT0;
	if (g_poly.light1)
		bits |= POLY_FORMAT_LIGHT1;
	if (g_poly.fogEnabled)
		bits |= POLY_FOG;

	if (g_poly.cullEnabled)
		bits |= (g_poly.cullFace == RenderFace::Front) ? POLY_CULL_FRONT : POLY_CULL_BACK;
	else
		bits |= POLY_CULL_NONE;

	if (g_poly.depthMaskEnabled)
		bits |= POLY_TRANS_SET_DEPTH;

	if (g_poly.depthTestEqual)
		bits |= POLY_DEPTH_TEST_EQUAL;

	glPolyFmt(bits);
}

void markPolyDirty() { g_poly.dirty = true; }

// -----------------------------------------------------------------------------
// Texture registry -- VERIFIED upload mechanism (glTexImageNtr2D/GL_RGBA),
// APPROXIMATED sub-image support (see renderTextureSubImageRgba below).
// -----------------------------------------------------------------------------
// glTexImageNtr2D() always replaces a texture's data wholesale; there is no
// partial/sub-rectangle upload on this hardware. Minecraft's atlas
// stitching and animated/procedural textures (lava, fire, the colormap-tinted
// leaves/water icons, ItemRenderer's dynamic icons) rely on
// renderTextureSubImageRgba() patching a region of an already-uploaded
// texture, so each texture keeps its own RGBA8 CPU-side copy here and a
// sub-image write patches that copy and re-uploads the whole thing. This
// costs real RAM (width*height*4 bytes per texture, held for the life of the
// texture) -- worth watching in DsiEarlyMemory.cpp's committed-heap number
// once real textures are loading.
struct DsiTexture
{
	int width = 0;
	int height = 0;
	bool blur = false;
	bool clamp = false;
	bool allocated = false;
	bool paletted = false; // Set by uploadTexture(): which VRAM format `allocated` actually used.
	// Set by renderTextureBeginUpload()'s highPrecision argument (RenderEngine.cpp
	// requests this for terrain.png/gui/items.png -- see isTileAtlasResource()):
	// skip the paletted GL_RGB256 attempt entirely and go straight to GL_RGBA.
	// Those two atlases are large, multi-material, gradient-heavy sheets that
	// routinely exceed the format's 256-colour-per-texture ceiling and were
	// getting crushed to as few as ~60 shared colours for the whole atlas
	// (tryUploadPaletted()'s quantShift loop bottoming out at shift=3) --
	// real-hardware reports described this as "all textures look flat, no
	// detail". Costs 2 bytes/pixel instead of 1 (e.g. +64KB for a 256x256
	// atlas) out of the 512KB texture-image budget; not applied to every
	// texture, just these two, so mob skins/gui.png/particles.png (which
	// already fit the exact palette) are unaffected.
	bool forceHighPrecision = false;
	// (No CPU-side pixel copy: see "DS / DS Lite texture path" below.)
	// Established once by a genuine full-image upload (renderTextureImageRgba)
	// and then REUSED, not rebuilt, by every later sub-image patch
	// (renderTextureSubImageRgba) -- see the long comment on
	// tryUploadWithStablePalette() below for why rebuilding from scratch on
	// every patch was the actual cause of the reported per-tile colour
	// flicker/cycling on terrain.png. stableQuantShift < 0 means "not
	// established yet, next upload must do a full (re)build".
	std::vector<std::uint16_t> stablePalette;
	int stableQuantShift = -1;

	// Real-hardware evidence (investigated this round: reported frame-time
	// spikes tracking chunk-heavy exploration): renderTextureSubImageRgba()
	// used to re-upload this texture's ENTIRE pixel data to the GPU on every
	// single call -- unavoidable on this hardware (glTexImageNtr2D() has no
	// partial upload; see that function's own comment), but
	// RenderEngine.cpp's updateDynamicTextures() calls it once per animated
	// TextureFX targeting this texture (lava/water/fire/portal can all patch
	// terrain.png in the same tick), each a full re-conversion (RGBA555 or
	// the palette-quantization scan) and DMA of up to 128KB, when at most one
	// upload is ever needed to show the tick's final combined state. This
	// flag defers that expensive re-upload: the cheap part (patching the CPU
	// shadow copy in tex.rgba) still happens immediately in
	// renderTextureSubImageRgba(), but the actual GPU upload is done once,
	// lazily, the next time this texture is actually bound for real drawing
	// (renderBindTexture() below) -- by then every patch this tick already
	// landed in the shadow copy, so one upload there shows the same final
	// pixels N separate uploads would have, for a fraction of the cost.
};

// How many bytes of the four 128 KB texture-image banks (DsiEarlyVideo.cpp)
// this slot's current upload actually holds: 0 if nothing is allocated, else
// 1 byte/pixel for the GL_RGB256 paletted path or 2 for GL_RGBA. Exists so a
// texture-upload failure (RenderEngine.cpp's DSi-only warning) can report how
// much of the 512 KB budget was already spoken for at that moment instead of
// just the one texture's own size -- real hardware already showed a valid
// power-of-two texture (gui/items.png, 256x256) failing this way, which only
// happens when the banks are full, and guessing what filled them wastes a
// round-trip to real hardware that a number in the log line does not.
std::size_t textureVramBytes(const DsiTexture& tex)
{
	if (!tex.allocated)
		return 0;
	return static_cast<std::size_t>(tex.width) * static_cast<std::size_t>(tex.height) * (tex.paletted ? 1u : 2u);
}

std::vector<DsiTexture> g_textures; // index 0 unused (0 means "no texture" in GL)
int g_boundTexture = 0;

// The colour a mesh without colours of its own is drawn in. The hardware
// keeps it; this copy is for the bottom-screen menus, which are drawn in
// software from what the game sends here (dsi/minecraft/BottomScreenMenu.h).
std::uint32_t g_currentRgb = 0xffffffu;

// Same dedup shape as g_boundTexture above, for the three capabilities that
// go straight to glEnable()/glDisable() instead of through g_poly's dirty-
// flag batching. 209 call sites across the engine toggle these (GUI draws,
// item/particle rendering, translucent terrain passes), many consecutively
// in the same state -- e.g. a run of opaque quads all calling
// renderDisable(Blend) between each other for no reason. -1 means "unknown"
// so the first real call for each always goes through; 0/1 afterwards skip
// the hardware write when the state already matches.
int g_texture2DEnabled = -1;
int g_alphaTestEnabled = -1;
// Fog belongs in this group too: unlike CullFace/Light0/Light1 (pure g_poly
// flags, no direct GL call at all), Fog's renderEnable/renderDisable cases
// call glEnable(GL_FOG)/glDisable(GL_FOG) unconditionally on every call --
// the exact gap the three above were added to close, just missed for this
// one. RenderGlobal.cpp alone toggles it several times a frame (sky pass,
// terrain pass, back to GUI/HUD), on top of every GuiScreen/FontRenderer/
// GuiIngame call that disables it before drawing 2D -- the same "many
// consecutive calls already in the right state" pattern as Blend.

DsiTexture* textureSlot(int name)
{
	if (name <= 0)
		return nullptr;
	if (static_cast<std::size_t>(name) >= g_textures.size())
		g_textures.resize(name + 1);
	return &g_textures[name];
}

// RGBA8 -> DS GL_RGBA (15-bit direct colour, 1-bit alpha). Bit layout VERIFIED
// against nds/arm9/video.h's ARGB16() macro: bit15=alpha, bits0-4=R, 5-9=G,
// 10-14=B. The alpha channel only has one bit on this hardware, so anything at
// or above the halfway point becomes fully opaque and anything below becomes
// fully transparent -- there is no partial-coverage alpha in this texture
// format (translucency for a whole polygon is a separate mechanism, see
// renderColor4f/POLY_ALPHA below).
void convertRgba8ToDs(const std::uint8_t* src, std::uint16_t* dst, int pixelCount)
{
	for (int i = 0; i < pixelCount; ++i)
	{
		const std::uint8_t r = src[i * 4 + 0];
		const std::uint8_t g = src[i * 4 + 1];
		const std::uint8_t b = src[i * 4 + 2];
		const std::uint8_t a = src[i * 4 + 3];
		dst[i] = static_cast<std::uint16_t>(
			((a >= 128) ? 0x8000 : 0) |
			(r >> 3) |
			((g >> 3) << 5) |
			((b >> 3) << 10));
	}
}

// Paletted (GL_RGB256) upload -- HALF the VRAM cost of GL_RGBA (1 byte per
// pixel instead of 2), tried before it below. Real-hardware data this
// session traced the remaining main-menu lag and the complete loss of 3D
// world rendering to the same root cause: the DS 3D engine's texture image
// VRAM is a hard 512 KB ceiling (DsiEarlyVideo.cpp's four 128 KB banks,
// already the hardware maximum for this data), and terrain.png/gui/items.png/
// gui/icons.png -- all confirmed exactly 256x256, a valid power-of-two size,
// so the earlier power-of-two fixes do not apply here -- are 128 KB each in
// GL_RGBA. Those three alone are 384 KB, and once font/gui.png and whatever
// else a real scene needs are also resident, gameplay's own essential
// textures were failing to fit at all, silently falling back to the same
// "never cached, retried from scratch on every bind" path already fixed for
// the menu's decorative textures -- except every failed bind here is a real
// SD decode+upload attempt in the middle of drawing a frame, not once at
// menu idle.
//
// GL_RGB256 stores one 8-bit palette index per pixel instead of a 16-bit
// colour: half the memory for any texture with 255 or fewer distinct opaque
// colours, which describes most block/item/icon pixel art (a handful of
// shades per material) even if it does not describe a photo-sourced
// panorama. Index 0 is reserved for GL_TEXTURE_COLOR0_TRANSPARENT ("this
// index is fully transparent"), the same 1-bit alpha convertRgba8ToDs()
// already uses for GL_RGBA -- no loss of transparency capability, just a
// different place the one alpha bit lives. If the source image has more
// than 255 distinct opaque colours (fails partway through the scan below),
// this returns false and the caller falls through to the existing GL_RGBA
// path unchanged -- trying this first can only help, never break a texture
// that does not fit it.
//
// O(pixel count) time: one pass building a 32768-entry (all possible RGB555
// values) direct-lookup table of "which palette index is this colour",
// rather than a linear search of the growing palette per pixel. Runs once
// per texture load (and once per animated sub-image update, same as
// convertRgba8ToDs() already does for every upload today -- not a new cost
// pattern, the same one this file already accepts), not per frame.
//
// quantShift clears that many low bits off each 5-bit RGB555 channel before
// dedup, so colours that only differ in a shade or two of anti-aliasing
// collapse onto the same palette entry: shift 0 is exact (today's original
// behaviour, unchanged for any texture that already fits in 255 colours --
// gui.png/icons.png/particles.png all measured fitting exactly, so none of
// them are affected), shift 4 leaves 2 levels per channel (8 colours total),
// which always fits and is the last resort.
enum class PalettedUploadResult { Success, ColorOverflow, SpaceExhausted };

// 4x4 Bayer ordered-dither matrix (values 0..15, i.e. sixteenths of one
// quantization step). Only used once quantShift > 0 -- a texture that fits
// the exact 255-colour palette (the common case: gui.png/icons.png/
// particles.png, and terrain.png/items.png most of the time now that the
// fire/portal re-upload waste is gone) is never touched by this, so nothing
// about the normal path changes. Once quantShift kicks in, each channel is
// rounded down to a multiple of a 2^quantShift step (see channelMask
// below); without dithering that shows up as visible banding -- flat
// colour steps instead of a smooth gradient, most noticeable exactly on the
// large gradient-heavy atlases (terrain.png/items.png) real-hardware logs
// show hitting shift 2-3 routinely. Biasing each pixel by its position in
// this fixed 4x4 pattern before truncating spreads that rounding error into
// a stipple instead of a hard edge -- same total palette size and upload
// cost (still exactly 1 byte/pixel, still one pass), just a less visually
// obvious loss.
constexpr std::uint8_t kBayer4x4[4][4] = {
	{  0,  8,  2, 10 },
	{ 12,  4, 14,  6 },
	{  3, 11,  1,  9 },
	{ 15,  7, 13,  5 },
};

// ---------------------------------------------------------------------------
// DS / DS Lite texture path: no CPU-side copy of any texture.
// ---------------------------------------------------------------------------
// The DSi version of this file kept a full RGBA8 shadow of every texture
// (256 KB each for terrain.png and gui/items.png alone) so that sub-image
// patches could re-quantize and re-upload the whole image. A 4 MB console
// cannot hold even one of those. Here the texture's VRAM allocation IS the
// only copy: a full upload converts the caller's pixels straight into VRAM,
// and a sub-image patch (animated water/lava/fire tiles, map items) converts
// just its own rectangle straight into VRAM in the format already chosen.
//
// Writing texture VRAM from the CPU needs banks A-D switched to LCD mode for
// the duration, exactly as libnds's own glTexImage2D() does internally.
//
// While the banks are in LCD mode the 3D engine has no textures at all, and it
// redraws the last submitted scene on every display refresh whether or not the
// game has a new frame ready. A write that lands while it is drawing shows up
// as a one-frame flash of untextured polygons. So every write first waits for
// the start of vertical blank (lines 192+), the only stretch where nothing is
// being rasterized; the engine starts on the next picture around line 214.
constexpr int kVblankFirstLine = 192;
constexpr int kVblankLastSafeStartLine = 204;

void waitForTextureWriteWindow()
{
	const int line = REG_VCOUNT;
	if (line < kVblankFirstLine || line > kVblankLastSafeStartLine)
		swiWaitForVBlank();
}

struct TextureVramWriteScope
{
	u32 saved;
	TextureVramWriteScope()
	{
		waitForTextureWriteWindow();
		saved = vramSetPrimaryBanks(VRAM_A_LCD, VRAM_B_LCD, VRAM_C_LCD, VRAM_D_LCD);
	}
	~TextureVramWriteScope() { vramRestorePrimaryBanks(saved); }
};

// Sub-image patches are not written the moment they arrive. Switching the
// texture banks to LCD mode mid-frame takes every texture away from the 3D
// engine for as long as the write lasts, and the animated terrain tiles patch
// their atlas several times a tick: on screen that is whole-scene texture
// flicker. Patches are staged here as finished 16-bit words and copied into
// VRAM in one go at the start of vertical blank (dsiFlushTexturePatches(),
// called from Display's swap), when nothing is being drawn.
//
// Record layout in the arena: destination pointer (2 words), word count, data.
constexpr int kPatchArenaWords = 4096; // 8 KB: a tick's worth of 16x16 tile patches
std::uint16_t g_patchArena[kPatchArenaWords];
int g_patchArenaUsed = 0;

void flushTexturePatches()
{
	if (g_patchArenaUsed == 0)
		return;
	TextureVramWriteScope unlock;
	int at = 0;
	while (at < g_patchArenaUsed)
	{
		std::uint16_t* dst = reinterpret_cast<std::uint16_t*>(
			static_cast<std::uintptr_t>(g_patchArena[at]) | (static_cast<std::uintptr_t>(g_patchArena[at + 1]) << 16));
		const int count = g_patchArena[at + 2];
		std::memcpy(dst, &g_patchArena[at + 3], static_cast<std::size_t>(count) * 2);
		at += 3 + count;
	}
	g_patchArenaUsed = 0;
}

// Stages `count` words for `dst`. A patch for a destination that is already
// staged replaces it in place: a slow frame runs several game ticks, each of
// which repaints the same animated tiles, and only the last one matters. When
// the arena is full anyway the pending patches are written out early, which
// costs a wait for the next vertical blank.
void queueTextureWords(std::uint16_t* dst, const std::uint16_t* words, int count)
{
	if (3 + count > kPatchArenaWords)
	{
		flushTexturePatches();
		TextureVramWriteScope unlock;
		std::memcpy(dst, words, static_cast<std::size_t>(count) * 2);
		return;
	}
	const std::uintptr_t address = reinterpret_cast<std::uintptr_t>(dst);
	const std::uint16_t addressLow = static_cast<std::uint16_t>(address & 0xFFFF);
	const std::uint16_t addressHigh = static_cast<std::uint16_t>(address >> 16);
	for (int at = 0; at < g_patchArenaUsed; at += 3 + g_patchArena[at + 2])
	{
		if (g_patchArena[at] == addressLow && g_patchArena[at + 1] == addressHigh && g_patchArena[at + 2] == count)
		{
			std::memcpy(&g_patchArena[at + 3], words, static_cast<std::size_t>(count) * 2);
			return;
		}
	}
	if (g_patchArenaUsed + 3 + count > kPatchArenaWords)
		flushTexturePatches();
	g_patchArena[g_patchArenaUsed++] = static_cast<std::uint16_t>(address & 0xFFFF);
	g_patchArena[g_patchArenaUsed++] = static_cast<std::uint16_t>(address >> 16);
	g_patchArena[g_patchArenaUsed++] = static_cast<std::uint16_t>(count);
	std::memcpy(&g_patchArena[g_patchArenaUsed], words, static_cast<std::size_t>(count) * 2);
	g_patchArenaUsed += count;
}

// 15-bit colour -> palette index. Replaces a 32768-entry (64 KB) lookup table
// with 3 KB of open addressing; a palette never holds more than 256 colours.
// Static, not on the stack: the main stack lives in the 16 KB DTCM.
class ColorIndexMap
{
	static constexpr int kSlots = 1024;
	static constexpr std::uint16_t kEmpty = 0xFFFF; // not a valid 15-bit colour
	std::uint16_t keys[kSlots];
	std::uint8_t values[kSlots];
	int used = 0;

	static int slotFor(std::uint16_t color) { return (color * 40503u >> 4) & (kSlots - 1); }

public:
	void clear()
	{
		std::memset(keys, 0xFF, sizeof(keys));
		used = 0;
	}

	int find(std::uint16_t color) const
	{
		for (int s = slotFor(color);; s = (s + 1) & (kSlots - 1))
		{
			if (keys[s] == color)
				return values[s];
			if (keys[s] == kEmpty)
				return -1;
		}
	}

	void put(std::uint16_t color, std::uint8_t index)
	{
		if (used >= kSlots * 3 / 4)
			return; // only ever a cache past the 256 real entries; never fill it
		int s = slotFor(color);
		while (keys[s] != kEmpty)
			s = (s + 1) & (kSlots - 1);
		keys[s] = color;
		values[s] = index;
		++used;
	}
};

ColorIndexMap g_colorIndexMap;

// Quantizes one RGBA8 texel at (x, y) to the 15-bit colour a palette at this
// quantShift stores. Returns false for a transparent texel (palette index 0).
inline bool quantizeTexel(const std::uint8_t* px, int x, int y, int quantShift, std::uint16_t& out)
{
	if (px[3] < 128)
		return false;
	std::uint8_t r8 = px[0], g8 = px[1], b8 = px[2];
	if (quantShift > 0)
	{
		const int bias = (kBayer4x4[y & 3][x & 3] * (1 << (quantShift + 3))) / 16;
		r8 = static_cast<std::uint8_t>(std::min(255, r8 + bias));
		g8 = static_cast<std::uint8_t>(std::min(255, g8 + bias));
		b8 = static_cast<std::uint8_t>(std::min(255, b8 + bias));
	}
	const std::uint8_t channelMask = static_cast<std::uint8_t>(~((1u << quantShift) - 1u) & 0x1Fu);
	const std::uint8_t r = (r8 >> 3) & channelMask;
	const std::uint8_t g = (g8 >> 3) & channelMask;
	const std::uint8_t b = (b8 >> 3) & channelMask;
	out = static_cast<std::uint16_t>(r | (g << 5) | (b << 10));
	return true;
}

int nearestPaletteIndex(const std::vector<std::uint16_t>& palette, std::uint16_t color15)
{
	if (palette.size() <= 1)
		return 0; // No real colour to match against yet.

	const int r = color15 & 0x1F;
	const int g = (color15 >> 5) & 0x1F;
	const int b = (color15 >> 10) & 0x1F;
	int bestIndex = 1;
	int bestDist = INT_MAX;
	for (std::size_t i = 1; i < palette.size(); ++i)
	{
		const int dr = r - (palette[i] & 0x1F);
		const int dg = g - ((palette[i] >> 5) & 0x1F);
		const int db = b - ((palette[i] >> 10) & 0x1F);
		const int dist = dr * dr + dg * dg + db * db;
		if (dist < bestDist)
		{
			bestDist = dist;
			bestIndex = static_cast<int>(i);
		}
	}
	return bestIndex;
}

// Full upload as 8-bit paletted (1 byte/texel of VRAM). Index 0 is transparent.
// Uploads a 256-colour texture's palette, padded to a whole number of 16-byte
// blocks: the GPU places such a palette in 16-byte steps, and libnds hands a
// very short one (2 colours: snow.png) an address in between, so the texture
// read black where its colours should have been.
bool uploadPalette(const std::vector<std::uint16_t>& palette)
{
	static std::uint16_t padded[256];
	const std::size_t count = palette.size();
	const std::size_t rounded = (count + 7u) & ~static_cast<std::size_t>(7u);
	if (count == rounded || rounded > 256)
		return glColorTableNtr(count, palette.data()) != 0;
	std::copy(palette.begin(), palette.end(), padded);
	std::fill(padded + count, padded + rounded, static_cast<std::uint16_t>(0));
	return glColorTableNtr(rounded, padded) != 0;
}

// Retries with coarser colour quantization until the image fits 255 colours;
// each retry simply overwrites the same VRAM, so no attempt costs any heap.
bool uploadPalettedDirect(int name, DsiTexture& tex, int param, const std::uint8_t* src)
{
	if (tex.width & 1)
		return false;

	glBindTexture(0, name);
	if (!glTexImage2D(0, 0, GL_RGB256, tex.width, tex.height, 0, param | GL_TEXTURE_COLOR0_TRANSPARENT, nullptr))
	{
		MC_LOG_WARN("dsi", "paletted upload rejected: %dx%d, GPU out of texture VRAM space, id=%d\n",
			tex.width, tex.height, name);
		return false;
	}
	std::uint16_t* dst = static_cast<std::uint16_t*>(glGetTexturePointer(name));
	if (!dst)
		return false;

	std::vector<std::uint16_t>& palette = tex.stablePalette;
	for (int quantShift = 0; quantShift <= 4; ++quantShift)
	{
		palette.clear();
		palette.reserve(256);
		palette.push_back(0); // Index 0's colour is irrelevant: GL_TEXTURE_COLOR0_TRANSPARENT hides it.
		g_colorIndexMap.clear();
		bool overflow = false;
		{
			TextureVramWriteScope unlock;
			for (int y = 0; y < tex.height && !overflow; ++y)
			{
				const std::uint8_t* row = src + static_cast<std::size_t>(y) * tex.width * 4;
				std::uint16_t* out = dst + static_cast<std::size_t>(y) * (tex.width / 2);
				for (int x = 0; x < tex.width; x += 2)
				{
					unsigned pair[2];
					for (int k = 0; k < 2; ++k)
					{
						std::uint16_t color15;
						if (!quantizeTexel(row + (x + k) * 4, x + k, y, quantShift, color15))
						{
							pair[k] = 0;
							continue;
						}
						int index = g_colorIndexMap.find(color15);
						if (index < 0)
						{
							if (palette.size() >= 256)
							{
								overflow = true;
								index = 0;
							}
							else
							{
								index = static_cast<int>(palette.size());
								g_colorIndexMap.put(color15, static_cast<std::uint8_t>(index));
								palette.push_back(color15);
							}
						}
						pair[k] = static_cast<unsigned>(index);
					}
					out[x / 2] = static_cast<std::uint16_t>(pair[0] | (pair[1] << 8));
					if (overflow)
						break;
				}
			}
		}
		if (overflow)
			continue;

		if (!uploadPalette(palette))
		{
			MC_LOG_WARN("dsi", "paletted upload's colour table rejected: %dx%d, %u colours, palette VRAM exhausted\n",
				tex.width, tex.height, (unsigned)palette.size());
			return false;
		}
		if (quantShift > 0)
			MC_LOG_INFO("dsi", "paletted upload used colour quantization (shift=%d, %u colours) to fit: %dx%d id=%d\n",
				quantShift, (unsigned)palette.size(), tex.width, tex.height, name);
		tex.stableQuantShift = quantShift;
		return true;
	}
	return false; // Unreachable in practice: shift 4 leaves at most 8 colours.
}

// Full upload as 16-bit direct colour (2 bytes/texel of VRAM, 1-bit alpha).
bool uploadDirectColor(int name, DsiTexture& tex, int param, const std::uint8_t* src)
{
	glBindTexture(0, name);
	glColorTableNtr(0, nullptr); // drop a palette left over from a paletted upload of this name
	if (!glTexImage2D(0, 0, GL_RGBA, tex.width, tex.height, 0, param, nullptr))
		return false;
	std::uint16_t* dst = static_cast<std::uint16_t*>(glGetTexturePointer(name));
	if (!dst)
		return false;
	TextureVramWriteScope unlock;
	convertRgba8ToDs(src, dst, tex.width * tex.height);
	return true;
}

// Uploads a whole image from caller-owned RGBA8 pixels. Nothing is retained.
bool uploadTexture(int name, DsiTexture& tex, const std::uint8_t* src)
{
	flushTexturePatches(); // staged patches must not land on reallocated memory
	if (tex.width <= 0 || tex.height <= 0 || !src)
		return false;

	int param = 0;
	if (!tex.clamp)
		param |= GL_TEXTURE_WRAP_S | GL_TEXTURE_WRAP_T;

	tex.stablePalette.clear();
	tex.stableQuantShift = -1;

	if (!tex.forceHighPrecision && uploadPalettedDirect(name, tex, param, src))
	{
		glTexParameter(0, param | GL_TEXTURE_COLOR0_TRANSPARENT);
		tex.paletted = true;
		return true;
	}

	if (uploadDirectColor(name, tex, param, src))
	{
		glTexParameter(0, param);
		tex.paletted = false;
		tex.stablePalette.clear();
		tex.stablePalette.shrink_to_fit();
		return true;
	}

	MC_LOG_WARN("dsi", "high-precision upload failed for %dx%d, falling back to paletted; vram=%u/512KB\n",
		tex.width, tex.height, (unsigned)(dsiTotalTextureVramBytes() / 1024u));

	if (tex.forceHighPrecision && uploadPalettedDirect(name, tex, param, src))
	{
		glTexParameter(0, param | GL_TEXTURE_COLOR0_TRANSPARENT);
		tex.paletted = true;
		return true;
	}

	tex.paletted = false;
	return false;
}


// -----------------------------------------------------------------------------
// Lightmap-as-vertex-colour -- ASSUMED UV convention.
// -----------------------------------------------------------------------------
// The DS 3D engine has exactly one texture unit -- no multitexture combiner
// stage -- unlike the Wii's GX (see RenderAPI_GX_WII.cpp, which uses real
// hardware multitexturing for this same lightmap). PS2's GS does have one but
// this backend takes the other approach PS2 could have taken too: bake the
// lightmap into the per-vertex colour instead. Minecraft's standard shading
// mode is POLY_MODULATION (texture x vertex colour, the libnds default), so
// setting the vertex colour to the looked-up lightmap colour right before each
// vertex achieves the same on-screen result as sampling a second texture and
// multiplying, at the cost of losing hardware bilinear filtering across
// lightmap texel boundaries (a soft lighting gradient becomes bands instead) --
// a real, visible quality loss worth revisiting once this can be seen running.
//
// OpenGlHelper::setLightmapTextureCoords() forwards normalized OpenGL texture
// coordinates (u, v in [0, 1]) exactly as the caller computed them for a real
// GL texture sampler; renderSetLightmapColors() is handed that same texture's
// full pixel data (count entries). This assumes the standard row-major square
// layout a 2D texture lookup implies -- index = round(v * (side-1)) * side +
// round(u * (side-1)), side = sqrt(count) -- rather than tracing the exact
// lightmap texture's dimensions through Minecraft.cpp/EntityRenderer.cpp,
// which is the first thing to check if lighting looks wrong (banded/blocky is
// expected and is the filtering loss above; discontinuous/scrambled would mean
// this indexing assumption is wrong).
std::vector<std::uint32_t> g_lightmapColors; // RGBA8, one std::uint32_t per texel
int g_lightmapUnit = -1; // OpenGL's GL_TEXTURE1_ARB-style enum for the lightmap unit, once seen
// sqrt(g_lightmapColors.size()), cached by renderSetLightmapColors() below --
// see lightmapColorAt()'s own comment for why this must not be recomputed
// there. 0 means "not a perfect square" (lightmapColorAt() no-ops on that),
// matching the old inline check's behaviour.
int g_lightmapSide = 0;

// Looks up the baked lightmap colour at (u, v) without touching GL state.
// Split out of applyLightmapColorAt() so a caller that ALSO has a per-vertex
// tint colour (see drawInterleavedMesh's hasBrightness+hasColor combine
// below) can multiply the two together before the one glColor call this
// hardware's single texture unit gets, instead of one silently overwriting
// the other. Returns false (leaving r8/g8/b8 untouched) exactly when there is
// no lightmap data to look up, same condition applyLightmapColorAt used to
// silently no-op on.
//
// Real-hardware performance concern raised this round, and correct: this now
// runs once per vertex on every lit/tinted mesh drawn, every frame (it used
// to no-op on the very first line, back when g_lightmapColors was never
// populated on DSi at all -- see renderSetLightmapColors()'s own history).
// The integer sqrt used to be recomputed HERE, per vertex -- up to 16
// iterations of multiply-and-compare on an FPU-less ARM9, thousands of times
// a frame for a chunk-heavy scene, for a value (g_lightmapColors' size,
// always exactly 256) that never changes between one call and the next.
// Hoisted into g_lightmapSide, computed once per frame in
// renderSetLightmapColors() below instead of once per vertex here.
bool lightmapColorAt(float u, float v, std::uint8_t& r8, std::uint8_t& g8, std::uint8_t& b8)
{
	if (g_lightmapColors.empty() || g_lightmapSide <= 0)
		return false;

	const int sqrtSide = g_lightmapSide;

	auto clampIndex = [](float value, int maxIndex) -> int
	{
		if (value < 0.0f) value = 0.0f;
		if (value > 1.0f) value = 1.0f;
		const int result = static_cast<int>(value * (maxIndex) + 0.5f);
		return result < 0 ? 0 : (result > maxIndex ? maxIndex : result);
	};

	const int col = clampIndex(u, sqrtSide - 1);
	const int row = clampIndex(v, sqrtSide - 1);
	const std::uint32_t packed = g_lightmapColors[static_cast<std::size_t>(row) * sqrtSide + col];

	r8 = static_cast<std::uint8_t>((packed >> 0) & 0xFF);
	g8 = static_cast<std::uint8_t>((packed >> 8) & 0xFF);
	b8 = static_cast<std::uint8_t>((packed >> 16) & 0xFF);
	return true;
}

// The light an entity stands in, and the colour it asked for. The game sets
// the first (a lightmap coordinate) and then the second (usually white), and
// on a PC the two meet in the second texture unit. Here they have to be
// multiplied by hand, or the colour simply replaces the light: the hand and
// every mob were as bright at midnight as at noon.
std::uint8_t g_lightMod[3] = {255, 255, 255};
std::uint8_t g_baseColor[3] = {255, 255, 255};

void emitLitColor()
{
	glColor3b(static_cast<std::uint8_t>((g_baseColor[0] * g_lightMod[0] + 127) / 255),
		static_cast<std::uint8_t>((g_baseColor[1] * g_lightMod[1] + 127) / 255),
		static_cast<std::uint8_t>((g_baseColor[2] * g_lightMod[2] + 127) / 255));
}

void setBaseColor(float r, float g, float b)
{
	const auto channel = [](float value) -> std::uint8_t
	{
		return value <= 0.0f ? 0 : value >= 1.0f ? 255 : static_cast<std::uint8_t>(value * 255.0f + 0.5f);
	};
	g_baseColor[0] = channel(r);
	g_baseColor[1] = channel(g);
	g_baseColor[2] = channel(b);
}

void applyLightmapColorAt(float u, float v)
{
	std::uint8_t r8, g8, b8;
	if (!lightmapColorAt(u, v, r8, g8, b8))
		return;
	g_lightMod[0] = r8;
	g_lightMod[1] = g8;
	g_lightMod[2] = b8;
	emitLitColor();
}

// -----------------------------------------------------------------------------
// Fog -- APPROXIMATED. The DS fog is a 32-entry density lookup table indexed
// by (depth >> shift) - offset, not GL's parametric density/start/end/mode.
// Rebuilding the table from GL-style parameters on every renderFogf() call
// would be the faithful approach; for now this only forwards the colour
// (renderFogColor -> glFogColor) and the table is all zeros (set once where
// GL_FOG is enabled, below): no distance fog is drawn at all yet. libnds has
// no default table; left unwritten, the registers keep what the previous
// program put there.
float g_fogDensity = 1.0f;
float g_fogStart = 0.0f;
float g_fogEnd = 1.0f;

} // namespace

// Sum of textureVramBytes() across every currently-allocated texture: how much
// of the 512 KB texture-image budget (DsiEarlyVideo.cpp's four banks) is
// actually spoken for right now. See dsi/DsiEarlyInit.h's declaration for who
// calls this and why.
// Copies a w x h block of a texture's texels out of video memory as DS colours
// (bit 15 set = opaque), for the bottom-screen HUD, which draws item icons and
// status sprites with the 2D engine. Texture memory is only readable while its
// banks are switched away from the 3D engine, so call this at vertical blank.
bool dsiReadTextureTexels(int texture, int x, int y, int w, int h, std::uint16_t* out, int* textureWidth)
{
	const DsiTexture* tex = textureSlot(texture);
	if (textureWidth)
		*textureWidth = tex ? tex->width : 0;
	if (!tex || !tex->allocated || x < 0 || y < 0 || x + w > tex->width || y + h > tex->height)
		return false;
	if (w == 0 || h == 0)
		return true; // only asking how wide the texture is: nothing to wait for
	const std::uint16_t* base = static_cast<const std::uint16_t*>(glGetTexturePointer(texture));
	if (!base)
		return false;

	TextureVramWriteScope unlock;
	for (int row = 0; row < h; ++row)
	{
		const std::size_t rowStart = static_cast<std::size_t>(y + row) * tex->width + x;
		for (int col = 0; col < w; ++col)
		{
			const std::size_t at = rowStart + col;
			std::uint16_t colour;
			if (tex->paletted)
			{
				// One byte a texel, two to a 16-bit cell; index 0 is transparent.
				const unsigned index = (base[at >> 1] >> ((at & 1) * 8)) & 0xFF;
				colour = (index != 0 && index < tex->stablePalette.size())
					? static_cast<std::uint16_t>(tex->stablePalette[index] | 0x8000) : 0;
			}
			else
				colour = base[at];
			*out++ = colour;
		}
	}
	return true;
}

// What the bottom-screen menus (dsi/minecraft/BottomScreenMenu.h) need to
// draw from a texture: its size, and its palette if it has one (index 0 is
// transparent). Any of the pointers may be null.
bool dsiTextureInfo(int texture, int* width, int* height, bool* paletted, const std::uint16_t** palette, int* paletteCount)
{
	const DsiTexture* tex = textureSlot(texture);
	if (!tex || !tex->allocated)
		return false;
	if (width) *width = tex->width;
	if (height) *height = tex->height;
	if (paletted) *paletted = tex->paletted;
	if (palette) *palette = tex->stablePalette.data();
	if (paletteCount) *paletteCount = static_cast<int>(tex->stablePalette.size());
	return true;
}

// Copies a block of texture memory as it lies there, in whole words, to `out`
// (which may itself be video memory). `packed`: a paletted texture's bytes,
// two texels to a word, x and w even. Otherwise a word a texel -- its palette
// index or its colour -- taking every (1 << thinning)th texel each way. Unlike
// dsiReadTextureTexels() this does not convert, so much more fits in the
// moment texture memory can be read; like it, it waits for that moment if
// called at any other time.
bool dsiReadTextureRaw(int texture, int x, int y, int w, int h, int thinning, bool packed, std::uint16_t* out)
{
	const DsiTexture* tex = textureSlot(texture);
	if (!tex || !tex->allocated || x < 0 || y < 0 || x + w > tex->width || y + h > tex->height)
		return false;
	if (packed && (!tex->paletted || (x & 1) || (w & 1) || (tex->width & 1)))
		return false;
	const std::uint16_t* base = static_cast<const std::uint16_t*>(glGetTexturePointer(texture));
	if (!base)
		return false;

	TextureVramWriteScope unlock;
	const int step = 1 << thinning;
	for (int row = 0; row < h; row += step)
	{
		const std::size_t rowStart = static_cast<std::size_t>(y + row) * tex->width + x;
		if (packed)
		{
			const std::uint16_t* from = base + (rowStart >> 1);
			for (int cell = 0; cell < (w >> 1); ++cell)
				*out++ = from[cell];
		}
		else if (tex->paletted)
			for (int col = 0; col < w; col += step)
			{
				const std::size_t at = rowStart + col;
				*out++ = (base[at >> 1] >> ((at & 1) * 8)) & 0xFF;
			}
		else
			for (int col = 0; col < w; col += step)
				*out++ = base[rowStart + col];
	}
	return true;
}

std::size_t dsiTotalTextureVramBytes()
{
	std::size_t total = 0;
	for (const DsiTexture& tex : g_textures)
		total += textureVramBytes(tex);
	return total;
}

// Same cost query as above, for one texture name's already-resolved GL id.
// Lets RenderEngine.cpp (which only knows resource-name -> id via its own
// textureMap, not this file's internals) print a per-texture breakdown, not
// just the running total.
std::size_t dsiTextureVramBytes(int name)
{
	const DsiTexture* tex = textureSlot(name);
	return tex ? textureVramBytes(*tex) : 0;
}

// -----------------------------------------------------------------------------
// Static / captured mesh replay -- VERIFIED per-call mapping (glBegin/
// glVertex3f/glTexCoord2f/glColor3b), APPROXIMATED overall performance: this
// still re-issues one GL call per vertex per frame instead of compiling to a
// native GPU command list (glCallList() takes a pre-packed FIFO buffer this
// engine does not build -- that would be the next step up, replaying a whole
// section with one async DMA'd call instead of N immediate-mode ones), the
// same limitation PS2's non-native-terrain-pipeline path has (see
// PLATFORM_NATIVE_TERRAIN_PIPELINE in PlatformConfig.h, left off for DSi).
// What IS precomputed now: a captured mesh's position data is converted to
// the GPU's native v16 fixed-point format once, when the mesh is captured
// (a chunk build), not on every one of the frames it is replayed across
// before the next rebuild -- see renderCaptureInterleaved()/
// drawCapturedMeshFast() below for why and the exact split.
// -----------------------------------------------------------------------------
namespace
{

// Every vertex position this engine submits goes through the same v16
// pre-scale dance -- see the full story where drawInterleavedMesh() uses
// these below. Hoisted to file scope so renderCaptureInterleaved()'s
// capture-time conversion (below) and this function's own draw-time
// conversion (for one-shot/dynamic meshes, which have no earlier "capture"
// step to move the cost into) apply the exact same constants.
constexpr float kVertexScale = 256.0f;
constexpr float kInvVertexScale = 1.0f / kVertexScale;
// Compiled section meshes store VERTEX10 positions (see the compile stage of
// dsiRepackCapturedMeshStep()): the same block * 16 integers, read by the GPU
// as 4.6 fixed point instead of 4.12, hence 64 times smaller a scale.
constexpr float kCompiledVertexScale = kVertexScale / 64.0f;

// A Minecraft interleaved vertex is always float3 position, float2 texcoord,
// RGBA8 colour, signed-byte3 normal, in whatever subset the mesh's hasTexture/
// hasColor/hasNormals/hasBrightness flags declare -- see RenderInterleavedMesh
// in RenderAPI.h. renderDrawInterleaved()'s job is to walk that buffer and
// issue one glVertex3f() (plus whatever glTexCoord2f()/glColor3b()/glNormal3f()
// precede it) per vertex.
// What a float is worth times 2^shift, as an integer cut toward zero, read
// straight out of its bits. The vertex formats of the 3D hardware are all
// "the number times a power of two", so this is every conversion a vertex
// needs, and it is a dozen instructions where the multiply-then-convert pair
// of software floating point calls it replaces was a couple of hundred. The
// results are the same ones those calls gave.
__attribute__((always_inline)) inline std::int32_t fixedFromFloatBits(std::uint32_t bits, int shift)
{
	const int exponent = static_cast<int>((bits >> 23) & 0xffu) - 150 + shift;
	if (exponent <= -24)
		return 0;
	const std::uint32_t mantissa = (bits & 0x7fffffu) | 0x800000u;
	const std::uint32_t magnitude = exponent >= 0 ? (exponent > 7 ? 0x7fffffffu : mantissa << exponent) : mantissa >> -exponent;
	return (bits >> 31) ? -static_cast<std::int32_t>(magnitude) : static_cast<std::int32_t>(magnitude);
}

inline int log2OfPowerOfTwo(int value)
{
	if (value <= 0 || (value & (value - 1)) != 0)
		return -1;
	int shift = 0;
	while ((1 << shift) < value)
		++shift;
	return shift;
}

// glPushMatrix() and a uniform scale by a whole number.
inline void pushVertexScale(int scale)
{
	glPushMatrix();
	MATRIX_SCALE = inttof32(scale);
	MATRIX_SCALE = inttof32(scale);
	MATRIX_SCALE = inttof32(scale);
}

// Vertices are read a word at a time: every buffer that reaches here is an
// array of 32-bit words (the Tessellator's, or a captured copy of it).
typedef std::uint32_t __attribute__((may_alias)) VertexWord;

// Sends vertices to the 3D hardware: the one loop behind everything that is
// not a compiled chunk mesh (models, text, the hand, particles, the HUD). An
// offset of -1 means the vertices do not carry that field; offsets and stride
// are in bytes and multiples of four. Colour and normal go out only when they
// change; the hardware keeps both between vertices. A normal is the hardware's
// cue to light the vertex, which replaces the colour, so it is repeated after
// every colour that is sent, as it was when each vertex sent its own.
//
// ARM code, not Thumb like the rest of the program, and optimised for speed:
// this loop is most of what drawing a mob or a line of text costs.
__attribute__((target("arm"), optimize("O2"), noinline))
void emitVertices(const std::uint8_t* base, int count, int stride, int brightnessOffset, int colorOffset,
	int normalOffset, int texCoordOffset, bool positionIsV16, bool texCoordIsT16)
{
	int texShiftU = -1, texShiftV = -1;
	if (texCoordOffset >= 0 && !texCoordIsT16)
	{
		const DsiTexture* tex = textureSlot(g_boundTexture);
		if (tex && tex->allocated)
		{
			texShiftU = log2OfPowerOfTwo(tex->width);
			texShiftV = log2OfPowerOfTwo(tex->height);
		}
		if (g_texture2DEnabled == 0)
			texCoordOffset = -1; // drawn untextured: the coordinates are not looked at
	}
	// A texture this file has no size for: libnds knows the one the hardware
	// is using, and converts through floating point.
	const bool texCoordByLibnds = texCoordOffset >= 0 && !texCoordIsT16 && (texShiftU < 0 || texShiftV < 0);
	const int lightmapSide = g_lightmapColors.empty() ? 0 : g_lightmapSide;
	if (lightmapSide <= 0)
		brightnessOffset = -1;
	const std::uint32_t* lightmap = brightnessOffset >= 0 ? g_lightmapColors.data() : nullptr;

	const int strideWords = stride >> 2;
	const int brightnessWord = brightnessOffset >> 2, colorWord = colorOffset >> 2;
	const int normalWord = normalOffset >> 2, texCoordWord = texCoordOffset >> 2;
	const VertexWord* vertex = reinterpret_cast<const VertexWord*>(base);

	std::uint32_t lastColor = 0xffffffffu, lastNormalBytes = 0xffffffffu;
	for (int i = 0; i < count; ++i, vertex += strideWords)
	{
		// Texture times lightmap times tint, the three-way product a second
		// texture unit would have made, in the one colour this hardware has.
		std::uint32_t color;
		if (brightnessOffset >= 0)
		{
			// The game's packed light: block light * 16 in the low half, sky
			// light * 16 in the high half, each picking a lightmap column/row.
			const std::uint32_t packed = vertex[brightnessWord];
			const int last = lightmapSide - 1;
			int col = static_cast<int>(((packed & 0xffffu) * last + 128u) >> 8);
			int row = static_cast<int>(((packed >> 16) * last + 128u) >> 8);
			if (col > last) col = last;
			if (row > last) row = last;
			const std::uint32_t light = lightmap[row * lightmapSide + col];
			std::uint32_t r = light & 0xffu, g = (light >> 8) & 0xffu, b = (light >> 16) & 0xffu;
			if (colorOffset >= 0)
			{
				const std::uint32_t tint = vertex[colorWord];
				r = r * (tint & 0xffu) / 255u;
				g = g * ((tint >> 8) & 0xffu) / 255u;
				b = b * ((tint >> 16) & 0xffu) / 255u;
			}
			color = RGB15(r >> 3, g >> 3, b >> 3);
		}
		else if (colorOffset >= 0)
		{
			const std::uint32_t tint = vertex[colorWord];
			color = ((tint >> 3) & 0x1fu) | ((tint >> 6) & 0x3e0u) | ((tint >> 9) & 0x7c00u);
		}
		else
			color = 0x7fffu;
		const bool colorSent = color != lastColor;
		if (colorSent)
		{
			GFX_COLOR = color;
			lastColor = color;
		}
		if (normalOffset >= 0)
		{
			const std::uint32_t normalBytes = vertex[normalWord] & 0xffffffu;
			if (colorSent || normalBytes != lastNormalBytes)
			{
				lastNormalBytes = normalBytes;
				const auto toV10 = [](std::uint32_t byte) -> std::uint32_t
				{
					const int component = static_cast<std::int8_t>(byte);
					return static_cast<std::uint32_t>(component >= 127 ? 511 : component * 512 / 127) & 0x3ffu;
				};
				GFX_NORMAL = toV10(normalBytes) | (toV10(normalBytes >> 8) << 10) | (toV10(normalBytes >> 16) << 20);
			}
		}
		if (texCoordOffset >= 0)
		{
			if (texCoordByLibnds)
			{
				float uv[2];
				std::memcpy(uv, vertex + texCoordWord, sizeof(uv));
				glTexCoord2f(uv[0], uv[1]);
			}
			else
			{
				std::uint32_t u = vertex[texCoordWord], v = vertex[texCoordWord + 1];
				if (!texCoordIsT16)
				{
					u = static_cast<std::uint32_t>(fixedFromFloatBits(u, texShiftU + 4));
					v = static_cast<std::uint32_t>(fixedFromFloatBits(v, texShiftV + 4));
				}
				GFX_TEX_COORD = (u & 0xffffu) | (v << 16);
			}
		}

		std::uint32_t x = vertex[0], y = vertex[1], z = vertex[2];
		if (!positionIsV16)
		{
			// A v16 is the number times 4096, and vertices are sent at 1/256
			// of their size (see drawInterleavedMesh()): times 16.
			x = static_cast<std::uint32_t>(fixedFromFloatBits(x, 4));
			y = static_cast<std::uint32_t>(fixedFromFloatBits(y, 4));
			z = static_cast<std::uint32_t>(fixedFromFloatBits(z, 4));
		}
		GFX_VERTEX16 = (y << 16) | (x & 0xffffu);
		GFX_VERTEX16 = z & 0xffffu;
	}
}

bool drawInterleavedMesh(const RenderInterleavedMesh& mesh)
{
	if (!mesh.data || mesh.count <= 0 || mesh.stride <= 0)
		return false;

	const std::uint8_t* base = static_cast<const std::uint8_t*>(mesh.data) + (std::size_t)mesh.first * mesh.stride;

	// The DS GPU has one alpha value per polygon batch (POLY_ALPHA, see
	// renderColor4f above), not per vertex -- there is no generalised
	// per-fragment blend the way a per-vertex alpha byte would imply. A
	// translucent Tessellator draw (GuiMainMenu's drawGradientRect vignette,
	// drawPanorama's sample cross-fade) carries its alpha in mesh.hasColor's
	// rgba[3], which the per-vertex glColor3b() call below drops on the
	// floor -- glColor3b has no alpha parameter, and nothing else in this
	// function ever reads rgba[3]. Net effect on real hardware: every such
	// draw came out fully opaque regardless of what alpha the caller asked
	// for. Average every vertex's alpha and latch that for the whole batch
	// before applyPolyFormatIfDirty() below picks it up: an approximation
	// for an actual gradient (the fade across the quad is lost, every vertex
	// renders at one flat alpha), but it turns "always opaque" into
	// "actually translucent", which is what every caller here expects and
	// previously never got. Averaging rather than sampling one vertex
	// matters concretely for drawGradientRect: its two calls for the menu
	// vignette are top-transparent/bottom-opaque and top-opaque/bottom-
	// transparent, so reading only the first vertex would render one of
	// them at alpha 0 -- effectively deleting it -- instead of the
	// in-between value the average gives both.
	//
	// Sampling first+last (not a full per-vertex scan) is enough: every
	// caller of this path is either uniform alpha across the whole mesh
	// (glyph batches -- a full menu screen's worth of text lands in one
	// draw call here, easily hundreds of vertices, all sharing FontRenderer's
	// one currentA -- and most other UI/terrain draws), where first == last
	// gives the exact value for free, or a straight linear gradient like
	// drawGradientRect's two quads, where the two endpoints alone already
	// average to the exact in-between value a full scan would compute (the
	// two middle vertices share one or the other endpoint's alpha, so they
	// add nothing a full scan wouldn't already cancel out). A full O(n) scan
	// here previously ran on every hundred-plus-vertex text batch every
	// frame on a CPU with no hardware float unit (arm946e-s+nofp) -- real,
	// measurable overhead for zero difference in the result for anything
	// this engine actually draws.
	if (mesh.hasColor)
	{
		std::uint8_t alphaFirst;
		std::memcpy(&alphaFirst, base + mesh.colorOffset + 3, sizeof(alphaFirst));
		std::uint8_t alphaLast = alphaFirst;
		if (mesh.count > 1)
			std::memcpy(&alphaLast, base + (std::size_t)(mesh.count - 1) * mesh.stride + mesh.colorOffset + 3, sizeof(alphaLast));
		const unsigned int alphaSum = static_cast<unsigned int>(alphaFirst) + static_cast<unsigned int>(alphaLast);
		g_poly.alpha31 = static_cast<std::uint8_t>((alphaSum * 31u + 255u) / 510u);
		markPolyDirty();
	}

	// A menu being drawn for the bottom screen: written down, not drawn here.
	if (g_dsiMenuCapturing)
	{
		const DsiTexture* tex = g_texture2DEnabled != 0 && mesh.hasTexture ? textureSlot(g_boundTexture) : nullptr;
		const bool textured = tex && tex->allocated;
		dsiMenuCaptureMesh(mesh, textured ? g_boundTexture : 0, textured ? tex->width : 0, textured ? tex->height : 0,
			g_currentRgb, g_poly.alpha31);
		return true;
	}

	applyPolyFormatIfDirty();

	GL_GLBEGIN_ENUM glPrimitive = GL_TRIANGLES;
	switch (mesh.primitive)
	{
		case RenderPrimitive::Triangles:
		case RenderPrimitive::TriangleStrip: // No native strip primitive is used
		case RenderPrimitive::TriangleFan:   // here; each vertex still gets emitted,
			glPrimitive = GL_TRIANGLES;       // just not connected as a strip/fan --
			break;                            // acceptable for Quads/Triangles, the
		case RenderPrimitive::Quads:          // only two primitives Minecraft's
			glPrimitive = GL_QUADS;           // Tessellator actually emits.
			break;
		default:
			return false;
	}

	// libnds's glVertex3f() converts straight to the DS vertex hardware's
	// native format: v16, a 16-bit signed 4.12 fixed-point value (see
	// floattov16() in nds/arm9/videoGL.h) that only represents roughly -8.0
	// to +7.9998 -- and the conversion happens on the raw float passed in,
	// BEFORE any modelview/projection matrix multiply (those run in much
	// wider 20.12 fixed point, in hardware, after this). Every caller of
	// this function submits vertices far outside +-8: GuiMainMenu's 2D
	// draws use screen-pixel coordinates directly (0 to 256/192, the logo
	// geometry out to 265), and nothing in the shared Tessellator/GuiScreen
	// code has ever had to think about this, because no other backend
	// (PC/PS2/Wii) has anything like it. Passed through unscaled, a
	// coordinate like this either silently wraps -- 256.0 and 192.0 are
	// both exact multiples of the v16 step (4096 units/px), so they wrap to
	// exactly 0.0 -- or lands somewhere else nonsensical. This is the real
	// hardware bug behind the DSi main menu photo: full-screen quads (the
	// darkening vignette) painting nothing, and the logo/splash text
	// collapsing into a garbled blob near the coordinate origin instead of
	// spanning the screen.
	//
	// Fix: scale every vertex down by kVertexScale before glVertex3f() sees
	// it, and push a matching glScalef(kVertexScale, ...) first, so the
	// GPU's own matrix multiply -- done in that wider fixed point, not v16
	// -- puts the geometry back where the caller meant it. kVertexScale is
	// 8x the screen's own longer dimension (256): comfortably covers every
	// 2D coordinate this engine draws (menus go out to a few hundred px at
	// most) and every chunk-local 3D vertex offset (well under 256/8 = 32
	// units) with a wide safety margin, while still leaving a v16 step of
	// 256/4096 = 1/16 unit -- far finer than this console's 256x192 screen
	// can show. Assumes GL_MODELVIEW is the active matrix mode, true for
	// every vertex-submitting draw in this engine (GL_PROJECTION is only
	// touched briefly for camera/ortho setup, never held across a
	// Tessellator draw).
	// kVertexScale/kInvVertexScale: file-scope now (see above) -- multiplying
	// by the reciprocal instead of dividing below is the same result
	// (kVertexScale is an exact power of two, so this reciprocal is exact
	// too, no precision lost), but division is one of the slower operations
	// a *hardware* FPU has, and this ARM9 (arm946e-s+nofp) has no FPU at all
	// -- every one of these was a soft-float library call, three per vertex,
	// every vertex, every draw call in the whole engine. Real cost on a menu
	// screen's text batch alone (a few hundred vertices).

	pushVertexScale(256);

	// Real-hardware performance regression this fixes: wiring up the lightmap
	// (see the hasBrightness/hasColor combine below) means a real glColor3b()
	// GPU FIFO write now happens for essentially every terrain vertex --
	// before that fix, an untinted lit vertex (mesh.hasBrightness but not
	// mesh.hasColor -- most block faces: dirt, stone, wood, anything without
	// a biome tint) issued NO colour command at all, since g_lightmapColors
	// was always empty and the whole branch below was unreachable. Frame
	// times roughly tripled once every one of those vertices started writing
	// GFX_COLOR. glColor3b() itself is one cheap register write, but this
	// hardware's geometry engine processes its command FIFO asynchronously
	// and can stall the CPU on a write if that FIFO is full -- plausible
	// given the FIFO now receives one extra command per vertex across an
	// entire visible chunk radius, every frame. Many adjacent vertices in a
	// flat, uniformly-lit face share the exact same final colour (same
	// lightmap bucket, no per-vertex tint), so track the last colour this
	// draw call actually issued and skip re-sending it when the next vertex
	// computes the identical value -- redundant state changes cost real FIFO
	// bandwidth for zero visual difference.
	glBegin(glPrimitive);
	emitVertices(base, mesh.count, mesh.stride,
		mesh.hasBrightness ? mesh.brightnessOffset : -1, mesh.hasColor ? mesh.colorOffset : -1,
		mesh.hasNormals ? mesh.normalOffset : -1, mesh.hasTexture ? mesh.texCoordOffset : -1,
		false, false);
	glEnd();
	glPopMatrix(1);

	return true;
}

} // namespace

// renderStaticMeshCreate/Destroy/Compile/Draw are NOT defined here: they are
// the generic platform/RenderStaticMesh.cpp implementation (shared by every
// backend that doesn't set PLATFORM_PERSISTENT_RENDER_MESH -- DSi doesn't;
// see PlatformConfig.h). platform/RenderStaticMesh.cpp is compiled
// unconditionally by Makefile.game's SOURCEDIRS (it has no per-backend
// filename suffix, so the RenderAPI_(PC|GL|GX_WII|GS_PS2).cpp exclusion
// grep never touches it). Defining them again here previously duplicated
// those four symbols and would fail at link time with a multiple-definition
// error against RenderStaticMesh.cpp's copies -- removed rather than kept as
// a second, coincidentally-identical implementation.

bool renderDrawInterleaved(const RenderInterleavedMesh& mesh)
{
	return drawInterleavedMesh(mesh);
}

// Verbatim byte-copy of the source interleaved buffer -- deliberately NOT
// pre-converting position here (see dsiRepackCapturedMeshStep() below for
// where that actually happens and why not here). This function has two
// different callers with two different expectations of its output format,
// and only one of them wants a converted result:
//   * platform/RenderStaticMesh.cpp's renderStaticMeshCompile(), for a
//     FINISHED mesh a caller is about to start replaying every frame --
//     this is the one dsiRepackCapturedMeshStep() targets, but it does so
//     as an explicit extra step the caller takes AFTER this returns (see
//     WorldRendererDsi.cpp's dsiBuildRendererStep()), not inside here.
//   * Tessellator::capture() (Tessellator.cpp), used by
//     WorldRendererDsi.cpp's incremental chunk builder purely to pull one
//     BOUNDED STEP's worth of vertices out of the live Tessellator buffer
//     into a vector it accumulates across many steps (dsiBuildRawBuffer) --
//     then re-wraps that accumulated buffer as a fresh RenderInterleavedMesh
//     with hardcoded stride/offsets (32/12/20/28, Tessellator's own fixed
//     layout) and feeds it back through renderStaticMeshCompile(). If this
//     function pre-converted position, that reused raw buffer would already
//     be in the converted format and the hardcoded offsets/stride on the
//     second pass would misread it -- silently, since both are just
//     same-sized int32 words to memcpy. Keeping this a pure byte mirror
//     keeps both callers' existing assumptions intact.
bool renderCaptureInterleaved(const RenderInterleavedMesh& mesh, RenderCapturedMesh& out, bool append)
{
	if (!mesh.data || mesh.count <= 0 || mesh.stride <= 0)
		return false;

	if (!append)
		out.clear();

	const std::size_t bytes = (std::size_t)mesh.count * mesh.stride;
	const std::size_t words = (bytes + sizeof(std::int32_t) - 1) / sizeof(std::int32_t);
	const std::size_t oldSize = out.raw.size();
	out.raw.resize(oldSize + words);
	std::memcpy(out.raw.data() + oldSize,
	            static_cast<const std::uint8_t*>(mesh.data) + (std::size_t)mesh.first * mesh.stride,
	            bytes);

	out.vertexCount += mesh.count;
	out.stride = mesh.stride;
	out.primitive = mesh.primitive;
	out.positionShort = mesh.positionShort;
	out.hasTexture = mesh.hasTexture;
	out.texCoordOffset = mesh.texCoordOffset;
	out.hasColor = mesh.hasColor;
	out.colorOffset = mesh.colorOffset;
	out.hasNormals = mesh.hasNormals;
	out.normalOffset = mesh.normalOffset;
	out.hasBrightness = mesh.hasBrightness;
	out.brightnessOffset = mesh.brightnessOffset;
	// positionIsV16 deliberately left at its default (false): see the
	// function banner above and dsiRepackCapturedMeshStep() below.

	return true;
}

// Length of the quad record that starts with this header word, as stage 1 of
// dsiRepackCapturedMeshStep() below writes them: 12 words when the four
// corners share a colour, 15 when they do not.
unsigned dsiCompiledQuadWords(std::uint32_t header)
{
	return header == FIFO_COMMAND_PACK(FIFO_COLOR, FIFO_TEX_COORD, FIFO_VERTEX10, FIFO_TEX_COORD) ? 12u : 15u;
}

// Converts a captured mesh's position field from float3 to an already-GPU-
// native v16 triple, and its texcoord field from normalized float2 to t16
// texel-space, in place -- called only by WorldRendererDsi.cpp, only on a
// section's finished, about-to-be-published mesh (dsiStagingMesh[pass].captured
// right after renderStaticMeshCompile() succeeds), never on the intermediate
// per-step buffers renderCaptureInterleaved() above also serves. Safe to call
// blind: positionIsV16/texCoordIsT16 make each half idempotent, and position
// is always exactly the first 12 bytes of every vertex in this engine's
// interleaved convention (there is no separate "position offset" field
// anywhere in RenderAPI.h -- drawInterleavedMesh() itself always reads it
// from vertex+0), so this changes nothing about the mesh's stride or any
// other field's offset: 3 floats in, 3 pre-widened v16 ints out, both exactly
// 12 bytes (texcoord: 2 floats/2 t16 ints, same idea).
//
// Why this matters: floattov16()/floattot16() (nds/arm9/videoGL.h: `(v16)((n)
// * (1<<12))`) are genuine float multiplies -- soft-float on this ARM9, which
// has no FPU at all (arm946e-s+nofp) -- and drawInterleavedMesh()'s
// glVertex3f()/glTexCoord2f() do that same work (position: 3 multiplies via
// kInvVertexScale then floattov16 again inside libnds; texcoord: scaled by
// the CURRENTLY BOUND texture's width/height, libnds's videoGL.c) for EVERY
// vertex, EVERY frame a mesh is drawn. A captured terrain section's geometry
// never changes between this call and the next rebuild (a block edit, or the
// section streaming in/out of render distance) -- typically hundreds of
// frames later -- so paying both conversions once here instead of every one
// of those frames is a straight win with no behaviour change: glVertex3v16()/
// glTexCoord2t16() (libnds's own doc comment on glVertex3f(): "Float version!
// Please, use glVertex3v16() instead.") reproduce the identical GPU-side
// value the float calls would have computed fresh each time. Texcoord is only
// safe to bake in here because the caller already confirmed this mesh is
// always drawn against terrainTextureId specifically (RenderExtraTerrainMeshes'
// CTM overlays rebind a different texture per group and must stay on the
// float glTexCoord2f() path instead -- see RenderCapturedMesh::texCoordIsT16's
// own comment) -- guarded on that texture actually being resident (width/
// height known); failing safe (leaving the float path in place) rather than
// baking in a bogus 0x0 scale is worth the one check.
//
// Once both conversions are done, also pre-packs the mesh's per-vertex GX
// FIFO command stream, so replaying it every frame is a single DMA transfer
// straight into the geometry engine's command port instead of this file's own
// per-vertex libnds call sequence in drawCapturedMeshFast() below
// (glColor3b()/glTexCoord2t16()/glVertex3v16(), each a real ARM9 function
// call with its own argument packing, run vertexCount times EVERY frame a
// section is drawn). Validated two ways before writing this, not guessed:
//   (1) libnds's own headers give the exact on-the-wire format the FIFO
//       register (GFX_FIFO, nds/arm9/video.h) expects: FIFO_COMMAND_PACK()
//       (nds/arm9/videoGL.h) packs up to 4 command IDs into one header word
//       (one byte per queued command, REG2ID()'d from each command
//       register's own address), immediately followed by each command's
//       parameter words in order -- COLOR takes 1 (glColor3b()'s
//       RGB15(r>>3,g>>3,b>>3)), TEX_COORD takes 1 (glTexCoord2t16()'s
//       TEXTURE_PACK(u,v)), VERTEX16 takes 2 (glVertex3v16()'s
//       ((u32)(u16)y<<16)|(x&0xFFFF) then z), NOP takes 0 -- so one
//       COLOR+TEX_COORD+VERTEX16+NOP record is exactly 5 words: the header
//       plus those 4 real parameter words.
//   (2) ClassiCube's own shipped, working DS/DSi backend
//       (github.com/ClassiCube/ClassiCube, src/nds/Graphics_NDS.c's
//       PreprocessTexturedVertices()/DSTexturedVertex/CallDrawList())
//       independently implements this exact technique, on the exact same
//       hardware, confirming both the format above and that this is a
//       real, proven win rather than a hopeful guess -- including the
//       detail that follows: ClassiCube's CallDrawList() does NOT go
//       through libnds's own glCallList() (which expects a leading word-
//       count prefix inside the list itself, since it can't otherwise know
//       how long a caller-built list is); it DMAs the pre-packed buffer
//       straight into GFX_FIFO via dmaSetParams(..., DMA_FIFO | wordCount),
//       passing the already-known word count directly instead of paying
//       for a prefix word this call site never needs. drawCapturedMeshFast()
//       below mirrors that exact DMA call, not glCallList().
//
// Fixed 5-word-per-vertex layout, one self-contained command header per
// vertex (matching ClassiCube's DSTexturedVertex struct, NOT this file's own
// emitColorIfChanged() run-length colour dedup in drawCapturedMeshFast()
// below): a per-vertex header must stand alone for a blind DMA replay to
// work, so a redundant GFX_COLOR word between two same-coloured vertices
// costs one packed word, not a function call -- cheap next to the per-vertex
// call overhead this removes. Only ever built for a mesh already fully
// converted to v16 position + t16 texcoord, with no normals (this path never
// emits a NORMAL command) and GL_QUADS primitives (this port's only
// captured-mesh shape).
//
// Budgeted and resumable across several calls (see
// DsiCapturedMeshRepack.h's own comment on this function for the full why --
// real-hardware evidence of a single-call "build" spike as high as 172ms when
// this used to run as one unconditional pass over a whole section's mesh --
// and the safety argument for calling it on a staging, unpublished mesh
// only): stage 0 does the position+texcoord conversion above, merged into one
// per-vertex pass (a given vertex's own conversion never depends on any
// other vertex, so nothing is lost combining them); stage 1 does the FIFO
// command compile above. The per-vertex colour/lightmap-combine logic in
// stage 1 below is kept in sync by hand with drawCapturedMeshFast()'s own
// identical loop (same existing precedent this file already follows for that
// pair) -- see that copy's own comments for why each branch exists.
bool dsiRepackCapturedMeshStep(RenderCapturedMesh& mesh, int terrainTextureId, int vertexBudget,
	int& stage, int& cursor)
{
	if (mesh.empty())
	{
		stage = 2;
		cursor = 0;
		return true;
	}
	if (stage >= 2)
		return true;
	if (vertexBudget <= 0)
		vertexBudget = mesh.vertexCount;

	std::uint8_t* raw = reinterpret_cast<std::uint8_t*>(mesh.raw.data());

	if (stage == 0)
	{
		// Texture residency is a per-mesh question, not a per-vertex one --
		// resolved once here, outside the per-vertex loop below.
		const DsiTexture* terrainTex = mesh.hasTexture ? textureSlot(terrainTextureId) : nullptr;
		const bool texResident = terrainTex && terrainTex->allocated && terrainTex->width > 0 && terrainTex->height > 0;
		const float texW = texResident ? static_cast<float>(terrainTex->width) : 0.0f;
		const float texH = texResident ? static_cast<float>(terrainTex->height) : 0.0f;
		const int texShiftU = texResident ? log2OfPowerOfTwo(terrainTex->width) : -1;
		const int texShiftV = texResident ? log2OfPowerOfTwo(terrainTex->height) : -1;

		const int endVertex = std::min(mesh.vertexCount, cursor + vertexBudget);
		for (int i = cursor; i < endVertex; ++i)
		{
			std::uint8_t* vertex = raw + (std::size_t)i * mesh.stride;

			// Integer conversions, as in emitVertices(): this runs for every
			// vertex of every chunk mesh built, and the software floating
			// point it replaces was most of what a build step's "repack" cost.
			VertexWord* words = reinterpret_cast<VertexWord*>(vertex);
			if (!mesh.positionIsV16)
			{
				words[0] = static_cast<std::uint32_t>(fixedFromFloatBits(words[0], 4));
				words[1] = static_cast<std::uint32_t>(fixedFromFloatBits(words[1], 4));
				words[2] = static_cast<std::uint32_t>(fixedFromFloatBits(words[2], 4));
			}

			if (mesh.hasTexture && texResident && !mesh.texCoordIsT16)
			{
				VertexWord* uv = words + (mesh.texCoordOffset >> 2);
				if (texShiftU >= 0 && texShiftV >= 0)
				{
					uv[0] = static_cast<std::uint32_t>(fixedFromFloatBits(uv[0], texShiftU + 4));
					uv[1] = static_cast<std::uint32_t>(fixedFromFloatBits(uv[1], texShiftV + 4));
				}
				else
				{
					float coords[2];
					std::memcpy(coords, uv, sizeof(coords));
					const std::int32_t uvT16[2] = {
						floattot16(coords[0] * texW),
						floattot16(coords[1] * texH),
					};
					std::memcpy(uv, uvT16, sizeof(uvT16));
				}
			}
		}
		cursor = endVertex;
		if (cursor < mesh.vertexCount)
			return false;

		mesh.positionIsV16 = true;
		if (mesh.hasTexture && texResident)
			mesh.texCoordIsT16 = true;
		// Texture not resident yet: fail safe -- texCoordIsT16 stays false,
		// this build's mesh keeps the (already v16-position) float-texcoord
		// draw path, and the next rebuild this section gets tries the
		// conversion again from scratch.
		stage = 1;
		cursor = 0;
		// Yield here rather than falling through to stage 1 in the same
		// call: keeps this call's added cost bounded to one stage's own
		// vertexBudget, the same shape as the per-block loop's own budget
		// above.
		return false;
	}

	// stage == 1: compile the GX FIFO command stream. Anything that fails
	// this eligibility guard (normals, non-quad primitive, texture never came
	// resident above) has nothing left to do and falls back to the ordinary
	// per-vertex draw path forever for this build.
	if (mesh.hasNormals || mesh.primitive != RenderPrimitive::Quads || !mesh.positionIsV16 || !mesh.texCoordIsT16 ||
	    (mesh.vertexCount & 3) != 0)
	{
		mesh.compiledCommands.clear();
		stage = 2;
		cursor = 0;
		return true;
	}

	// Packed a quad at a time, 12 or 15 words instead of the 20 that one
	// COLOR + TEX_COORD + VERTEX16 record per vertex took:
	//   - VERTEX10 (one word) instead of VERTEX16 (two). Nothing is lost: with
	//     kVertexScale 256 a v16 here is already block * 16, so a section's
	//     0..16 blocks are 0..256, inside VERTEX10's signed 10 bits. The draw
	//     call scales by kCompiledVertexScale to match (10-bit fields are 4.6
	//     fixed point where VERTEX16's are 4.12).
	//   - one COLOR for the quad when its four corners agree (flat lighting),
	//     which is most terrain.
	//   - four commands share each header word; a per-vertex record wasted a
	//     quarter of its header on a NOP.
	// A section's compiled mesh was the largest thing on the 4 MB heap.
	const std::uint32_t kFlatHeader0 = FIFO_COMMAND_PACK(FIFO_COLOR, FIFO_TEX_COORD, FIFO_VERTEX10, FIFO_TEX_COORD);
	const std::uint32_t kFlatHeader1 = FIFO_COMMAND_PACK(FIFO_VERTEX10, FIFO_TEX_COORD, FIFO_VERTEX10, FIFO_TEX_COORD);
	const std::uint32_t kFlatHeader2 = FIFO_COMMAND_PACK(FIFO_VERTEX10, FIFO_NOP, FIFO_NOP, FIFO_NOP);
	const std::uint32_t kSmoothHeader0 = FIFO_COMMAND_PACK(FIFO_COLOR, FIFO_TEX_COORD, FIFO_VERTEX10, FIFO_COLOR);
	const std::uint32_t kSmoothHeader1 = FIFO_COMMAND_PACK(FIFO_TEX_COORD, FIFO_VERTEX10, FIFO_COLOR, FIFO_TEX_COORD);
	const std::uint32_t kSmoothHeader2 = FIFO_COMMAND_PACK(FIFO_VERTEX10, FIFO_COLOR, FIFO_TEX_COORD, FIFO_VERTEX10);

	if (cursor == 0)
	{
		mesh.compiledCommands.clear();
		mesh.compiledCommands.reserve((std::size_t)(mesh.vertexCount / 4) * 15u);
	}

	// Whole quads only: a budget that is not a multiple of four must not
	// leave half a quad for the next call.
	const int lightmapSide = g_lightmapColors.empty() ? 0 : g_lightmapSide;
	const int quadBudget = vertexBudget < 4 ? 4 : (vertexBudget & ~3);
	const int endVertex = std::min(mesh.vertexCount, cursor + quadBudget);
	std::uint32_t quadColor[4] = {0u, 0u, 0u, 0u};
	std::uint32_t quadTex[4] = {0u, 0u, 0u, 0u};
	std::uint32_t quadPos[4] = {0u, 0u, 0u, 0u};

	for (int i = cursor; i < endVertex; ++i)
	{
		const std::uint8_t* vertex = raw + (std::size_t)i * mesh.stride;

		std::uint8_t r = 255, g = 255, b = 255;
		bool haveLightmapColor = false;
		std::uint8_t lightmapR = 255, lightmapG = 255, lightmapB = 255;
		if (mesh.hasBrightness && lightmapSide > 0)
		{
			// The same lookup emitVertices() makes, in integers.
			std::uint32_t packedBrightness = 0;
			std::memcpy(&packedBrightness, vertex + mesh.brightnessOffset, sizeof(packedBrightness));
			const int last = lightmapSide - 1;
			int col = static_cast<int>(((packedBrightness & 0xffffu) * last + 128u) >> 8);
			int row = static_cast<int>(((packedBrightness >> 16) * last + 128u) >> 8);
			if (col > last) col = last;
			if (row > last) row = last;
			const std::uint32_t light = g_lightmapColors[static_cast<std::size_t>(row) * lightmapSide + col];
			lightmapR = static_cast<std::uint8_t>(light & 0xffu);
			lightmapG = static_cast<std::uint8_t>((light >> 8) & 0xffu);
			lightmapB = static_cast<std::uint8_t>((light >> 16) & 0xffu);
			haveLightmapColor = true;
		}
		if (mesh.hasColor)
		{
			std::uint8_t rgba[4];
			std::memcpy(rgba, vertex + mesh.colorOffset, sizeof(rgba));
			if (haveLightmapColor)
			{
				r = static_cast<std::uint8_t>((static_cast<int>(lightmapR) * rgba[0]) / 255);
				g = static_cast<std::uint8_t>((static_cast<int>(lightmapG) * rgba[1]) / 255);
				b = static_cast<std::uint8_t>((static_cast<int>(lightmapB) * rgba[2]) / 255);
			}
			else
			{
				r = rgba[0]; g = rgba[1]; b = rgba[2];
			}
		}
		else if (haveLightmapColor)
		{
			r = lightmapR; g = lightmapG; b = lightmapB;
		}

		std::int32_t uvT16[2];
		std::memcpy(uvT16, vertex + mesh.texCoordOffset, sizeof(uvT16));
		std::int32_t posV16[3];
		std::memcpy(posV16, vertex, sizeof(posV16));

		const int corner = (i - cursor) & 3;
		quadColor[corner] = static_cast<std::uint32_t>(RGB15(r >> 3, g >> 3, b >> 3));
		quadTex[corner] = static_cast<std::uint32_t>(TEXTURE_PACK(static_cast<t16>(uvT16[0]), static_cast<t16>(uvT16[1])));
		std::uint32_t packedPos = 0u;
		for (int axis = 0; axis < 3; ++axis)
		{
			// Section-local, so always in range; clamped all the same, since
			// a wrapped coordinate would throw a vertex across the section.
			const std::int32_t v = posV16[axis] < -512 ? -512 : (posV16[axis] > 511 ? 511 : posV16[axis]);
			packedPos |= (static_cast<std::uint32_t>(v) & 0x3FFu) << (axis * 10);
		}
		quadPos[corner] = packedPos;
		if (corner != 3)
			continue;

		std::vector<std::uint32_t>& commands = mesh.compiledCommands;
		if (quadColor[0] == quadColor[1] && quadColor[0] == quadColor[2] && quadColor[0] == quadColor[3])
		{
			const std::uint32_t words[12] = {
				kFlatHeader0, quadColor[0], quadTex[0], quadPos[0], quadTex[1],
				kFlatHeader1, quadPos[1], quadTex[2], quadPos[2], quadTex[3],
				kFlatHeader2, quadPos[3],
			};
			commands.insert(commands.end(), words, words + 12);
		}
		else
		{
			const std::uint32_t words[15] = {
				kSmoothHeader0, quadColor[0], quadTex[0], quadPos[0], quadColor[1],
				kSmoothHeader1, quadTex[1], quadPos[1], quadColor[2], quadTex[2],
				kSmoothHeader2, quadPos[2], quadColor[3], quadTex[3], quadPos[3],
			};
			commands.insert(commands.end(), words, words + 15);
		}
	}
	cursor = endVertex;
	if (cursor < mesh.vertexCount)
		return false;

	// Reserved for the all-smooth worst case; hand back what flat quads saved
	// (not for a scratch mesh, whose storage is kept for the next step).
	if (!mesh.keepStorage)
		mesh.compiledCommands.shrink_to_fit();

	// Compiled. Everything drawCapturedMeshFast() needs is now in
	// compiledCommands except the polygon alpha it derives from the first and
	// last vertex colours, so keep that one number and free the raw vertices.
	if (mesh.hasColor)
	{
		std::uint8_t alphaFirst;
		std::memcpy(&alphaFirst, raw + mesh.colorOffset + 3, sizeof(alphaFirst));
		std::uint8_t alphaLast = alphaFirst;
		if (mesh.vertexCount > 1)
			std::memcpy(&alphaLast, raw + (std::size_t)(mesh.vertexCount - 1) * mesh.stride + mesh.colorOffset + 3, sizeof(alphaLast));
		const unsigned int alphaSum = static_cast<unsigned int>(alphaFirst) + static_cast<unsigned int>(alphaLast);
		const float averageAlpha = static_cast<float>(alphaSum) / (255.0f * 2.0f);
		mesh.compiledAlpha31 = static_cast<std::uint8_t>(averageAlpha * 31.0f + 0.5f);
	}
	mesh.rawReleased = true;
	if (mesh.keepStorage)
		mesh.raw.clear();
	else
		std::vector<std::int32_t>().swap(mesh.raw);

	stage = 2;
	cursor = 0;
	return true;
}

namespace
{

// Draw-time counterpart of drawInterleavedMesh() above, for captured meshes:
// identical per-vertex colour/lightmap/normal/texcoord handling (kept in
// sync by hand -- the two diverge only in how position reaches the GPU).
// mesh.positionIsV16 tells this which of two sources drove the capture: a
// section dsiRepackCapturedMeshStep() already converted (take the pre-
// converted v16 triple straight off the buffer, glVertex3v16(), no
// per-frame float math), or anything else that goes through the generic
// RenderStaticMesh path without that extra step -- RenderGlobal.cpp's sky/
// star meshes, GuiIngame.cpp's HUD caches -- which still carries plain
// float position and needs the same conversion drawInterleavedMesh() does.
bool drawCapturedMeshFast(const RenderCapturedMesh& mesh)
{
	if (g_dsiMenuCapturing)
		return true; // a menu for the bottom screen: only what the Tessellator draws is taken

	if (mesh.empty())
		return false;

	const std::uint8_t* base = reinterpret_cast<const std::uint8_t*>(mesh.raw.data());

	// Two one-shot diagnostics that used to live here -- the original "terrain
	// has no texture pattern at all" check, and the grass/leaves grey-tint
	// brightness-decoding investigation -- were removed once both bugs they
	// were chasing were confirmed fixed by the user on real hardware. See git
	// history if either investigation is needed again.

	// Same translucency approximation as drawInterleavedMesh() -- see its
	// own comment on why first+last vertex alpha is sampled, not scanned.
	if (mesh.hasColor && mesh.rawReleased)
	{
		g_poly.alpha31 = mesh.compiledAlpha31;
		markPolyDirty();
	}
	else if (mesh.hasColor)
	{
		std::uint8_t alphaFirst;
		std::memcpy(&alphaFirst, base + mesh.colorOffset + 3, sizeof(alphaFirst));
		std::uint8_t alphaLast = alphaFirst;
		if (mesh.vertexCount > 1)
			std::memcpy(&alphaLast, base + (std::size_t)(mesh.vertexCount - 1) * mesh.stride + mesh.colorOffset + 3, sizeof(alphaLast));
		const unsigned int alphaSum = static_cast<unsigned int>(alphaFirst) + static_cast<unsigned int>(alphaLast);
		g_poly.alpha31 = static_cast<std::uint8_t>((alphaSum * 31u + 255u) / 510u);
		markPolyDirty();
	}

	applyPolyFormatIfDirty();

	GL_GLBEGIN_ENUM glPrimitive = GL_TRIANGLES;
	switch (mesh.primitive)
	{
		case RenderPrimitive::Triangles:
		case RenderPrimitive::TriangleStrip:
		case RenderPrimitive::TriangleFan:
			glPrimitive = GL_TRIANGLES;
			break;
		case RenderPrimitive::Quads:
			glPrimitive = GL_QUADS;
			break;
		default:
			return false;
	}

	pushVertexScale(mesh.compiledCommands.empty() && mesh.dsiPages.empty() ? 256 : 4);

	if (!mesh.dsiPages.empty())
	{
		// A chunk section: the same command stream as the fast path below,
		// held in pooled pages, each sent as a list of its own.
		glBegin(glPrimitive);
		while (dmaBusy(0) || dmaBusy(1) || dmaBusy(2) || dmaBusy(3))
			;
		for (std::uint16_t page = mesh.dsiPages.firstPage(); page != DsiMeshPages::kNone; page = DsiMeshPages::nextPage(page))
		{
			dmaSetParams(0, DsiMeshPages::pageWords(page), (void*)&GFX_FIFO,
			             DMA_FIFO | static_cast<std::uint32_t>(DsiMeshPages::pageWordCount(page)));
			while (dmaBusy(0))
				;
		}
		glEnd();
		glPopMatrix(1);
		return true;
	}

	if (!mesh.compiledCommands.empty())
	{
		// Fast path: dsiRepackCapturedMeshStep() (see its own banner comment
		// above) already pre-packed every quad's COLOR/TEX_COORD/VERTEX10
		// command record once, back when this section's mesh was repacked --
		// replay it as a single DMA transfer straight into the geometry
		// engine's FIFO port instead of the per-vertex libnds call loop below
		// (which still handles every mesh this backend draws that ISN'T
		// eligible for pre-compilation: anything with normals, a non-quad
		// primitive, or not yet through dsiRepackCapturedMeshStep() at all).
		//
		// Mirrors ClassiCube's own CallDrawList() (src/nds/Graphics_NDS.c),
		// not libnds's higher-level glCallList(): glCallList() expects a
		// leading word-count prefix baked into the list, since it can't
		// otherwise know how long a general caller-built list is. This call
		// site already knows the exact word count -- mesh.compiledCommands
		// is always a whole number of packed quad records (12 or 15 words),
		// by construction in dsiRepackCapturedMeshStep() above -- so it
		// skips that prefix and DMAs the buffer directly -- the same
		// technique, minus a redundant word, and
		// validated against ClassiCube's real, shipped implementation of
		// exactly this DMA call rather than assumed.
		glBegin(glPrimitive);
		while (dmaBusy(0) || dmaBusy(1) || dmaBusy(2) || dmaBusy(3))
			;
		dmaSetParams(0, mesh.compiledCommands.data(), (void*)&GFX_FIFO,
		             DMA_FIFO | static_cast<std::uint32_t>(mesh.compiledCommands.size()));
		while (dmaBusy(0))
			;
		glEnd();
		glPopMatrix(1);
		return true;
	}

	glBegin(glPrimitive);
	emitVertices(base, mesh.vertexCount, mesh.stride,
		mesh.hasBrightness ? mesh.brightnessOffset : -1, mesh.hasColor ? mesh.colorOffset : -1,
		mesh.hasNormals ? mesh.normalOffset : -1, mesh.hasTexture ? mesh.texCoordOffset : -1,
		mesh.positionIsV16, mesh.texCoordIsT16);
	glEnd();
	glPopMatrix(1);

	return true;
}

} // namespace

bool renderDrawCaptured(const RenderCapturedMesh& mesh)
{
	return drawCapturedMeshFast(mesh);
}

void renderDrawGlyphRun(const RenderGlyph* glyphs, int count)
{
	if (glyphs == nullptr || count <= 0 || g_dsiMenuCapturing)
		return;
	const DsiTexture* tex = textureSlot(g_boundTexture);
	if (tex == nullptr || !tex->allocated)
		return;
	// A letter's picture is a sixteenth of the sheet each way. Texture
	// coordinates are in sixteenths of a texel.
	const std::uint32_t cellU = static_cast<std::uint32_t>(tex->width), cellV = static_cast<std::uint32_t>(tex->height);

	g_poly.alpha31 = 31;
	markPolyDirty();
	applyPolyFormatIfDirty();
	pushVertexScale(256);
	glBegin(GL_QUADS);
	std::uint32_t lastColor = 0xffffffffu;
	for (int i = 0; i < count; ++i)
	{
		const RenderGlyph& glyph = glyphs[i];
		if (glyph.rgb15 != lastColor)
		{
			lastColor = glyph.rgb15;
			GFX_COLOR = lastColor;
		}
		// The same corners FontRenderer gives a letter: 7.99 pixels square,
		// so that the neighbouring picture never bleeds in.
		const std::uint32_t u0 = (glyph.glyph & 15u) * cellU, v0 = (glyph.glyph >> 4) * cellV;
		const std::uint32_t u1 = u0 + cellU - 1u, v1 = v0 + cellV - 1u;
		const std::uint32_t x0 = static_cast<std::uint32_t>(glyph.x * 16) & 0xffffu, x1 = (x0 + 127u) & 0xffffu;
		const std::uint32_t y0 = static_cast<std::uint32_t>(glyph.y * 16) & 0xffffu, y1 = (y0 + 127u) & 0xffffu;
		GFX_TEX_COORD = u0 | (v1 << 16);
		GFX_VERTEX16 = x0 | (y1 << 16);
		GFX_VERTEX16 = 0;
		GFX_TEX_COORD = u1 | (v1 << 16);
		GFX_VERTEX_XY = x1 | (y1 << 16);
		GFX_TEX_COORD = u1 | (v0 << 16);
		GFX_VERTEX_XY = x1 | (y0 << 16);
		GFX_TEX_COORD = u0 | (v0 << 16);
		GFX_VERTEX_XY = x0 | (y0 << 16);
	}
	glEnd();
	glPopMatrix(1);
}

// -----------------------------------------------------------------------------
// State -- VERIFIED unless noted.
// -----------------------------------------------------------------------------

// Texturing, blending and fog are NOT switched through glEnable()/glDisable().
// Those write DISP3DCNT, one register for the whole picture, and the 3D engine
// reads it when it rasterizes -- which it does on every display refresh, from
// the last finished scene, while the game is already part-way through
// submitting the next one. Whatever the bits happen to be at that instant
// applies to every polygon on screen: if the game was in the middle of the
// untextured sky or a HUD bar, the entire scene came out as flat colour for
// that refresh (the "one-frame untextured flash"), and likewise without fog
// or with opaque water.
//
// So the three bits are turned on once and left alone, and the state travels
// with the polygons instead, through the geometry FIFO:
//   - texturing off = texture format 0 for the polygons that follow,
//   - fog           = the per-polygon fog flag (g_poly.fogEnabled),
//   - blending      = the per-polygon alpha (31 is opaque either way).
void ensureGlobal3dBits()
{
	static bool done = false;
	if (done)
		return;
	done = true;
	glEnable(GL_TEXTURE_2D | GL_BLEND | GL_FOG);
	// The fog table, its offset and its shift are hardware registers that
	// nothing else here writes, and neither libnds nor a restart clears them:
	// on a real console they hold whatever the program before this one left
	// (a flashcart menu, another game), which showed as thick fog on some
	// starts and none on others. Until the table follows the game's fog
	// distances (see the fog comment block above) it is set to no fog at all,
	// which is what a console switched on cold, and every emulator, gave.
	for (int i = 0; i < 32; ++i)
		glFogDensity(i, 0);
	glFogOffset(0x7FFF);
	glFogShift(0);
}

void renderEnable(RenderCapability capability)
{
	ensureGlobal3dBits();
	switch (capability)
	{
		case RenderCapability::Texture2D:
			// The lightmap unit is selected: this is the game switching its
			// lightmap on or off, which is vertex colour here. The DS's one
			// texture unit is the block texture and is not involved.
			if (g_lightmapUnit != -1) break;
			if (g_texture2DEnabled == 1) break;
			g_texture2DEnabled = 1;
			if (g_boundTexture > 0)
				glBindTexture(0, g_boundTexture);
			break;
		case RenderCapability::AlphaTest:
			if (g_alphaTestEnabled == 1) break;
			g_alphaTestEnabled = 1;
			glEnable(GL_ALPHA_TEST);
			break;
		case RenderCapability::Blend:
			break;
		case RenderCapability::Fog:
			g_poly.fogEnabled = true;
			markPolyDirty();
			break;
		case RenderCapability::CullFace:  g_poly.cullEnabled = true; markPolyDirty(); break;
		case RenderCapability::Light0:    g_poly.light0 = true; markPolyDirty(); break;
		case RenderCapability::Light1:    g_poly.light1 = true; markPolyDirty(); break;
		// APPROXIMATED: DS has no ColorMaterial/DepthTest-disable/Normalize/
		// RescaleNormal/PolygonOffsetFill/Lighting-as-a-toggle equivalents.
		// Lighting itself is implied by Light0/Light1 being on; the rest are
		// safe no-ops on this hardware (DepthTest is always on for opaque
		// polygons -- see renderDepthMask for the closest available control).
		default: break;
	}
}

void renderDisable(RenderCapability capability)
{
	ensureGlobal3dBits();
	switch (capability)
	{
		case RenderCapability::Texture2D:
			if (g_lightmapUnit != -1)
			{
				// The lightmap going off (EntityRenderer::disableLightmap).
				g_lightMod[0] = g_lightMod[1] = g_lightMod[2] = 255;
				break; // lightmap unit: see renderEnable()
			}
			if (g_texture2DEnabled == 0) break;
			g_texture2DEnabled = 0;
			// "No texture" for the polygons that follow. Through libnds, not
			// only the register: glBindTexture() returns early when asked for
			// the texture it believes is active, so after a bare register
			// write, re-enabling with the same texture bound did nothing and
			// everything stayed white until some other texture was bound
			// (tool icons after a damage bar, the block in the player's hand).
			glBindTexture(0, 0);
			GFX_TEX_FORMAT = 0;
			break;
		case RenderCapability::AlphaTest:
			if (g_alphaTestEnabled == 0) break;
			g_alphaTestEnabled = 0;
			glDisable(GL_ALPHA_TEST);
			break;
		case RenderCapability::Blend:
			break;
		case RenderCapability::Fog:
			g_poly.fogEnabled = false;
			markPolyDirty();
			break;
		case RenderCapability::CullFace:  g_poly.cullEnabled = false; markPolyDirty(); break;
		case RenderCapability::Light0:    g_poly.light0 = false; markPolyDirty(); break;
		case RenderCapability::Light1:    g_poly.light1 = false; markPolyDirty(); break;
		default: break;
	}
}

// APPROXIMATED: the DS 3D engine has no generalised src/dst blend-factor
// pipeline, only "this polygon has alpha N" (POLY_ALPHA, applied through
// renderColor4f below) plus the GL_BLEND on/off toggle above. Minecraft only
// ever calls this with (SrcAlpha, OneMinusSrcAlpha) or (SrcAlpha,
// OneMinusSrcAlpha)-equivalent pairs for normal translucency, which is exactly
// what POLY_ALPHA already does, so the factors themselves are intentionally
// ignored rather than rejected.
void renderBlendFunc(RenderBlendFactor source, RenderBlendFactor destination)
{
	(void)source;
	(void)destination;
}

void renderDepthMask(bool enabled)
{
	g_poly.depthMaskEnabled = enabled;
	markPolyDirty();
}

// FIXED, then found to have over-corrected into a worse real-hardware bug --
// see the second half of this comment for the actual current behaviour.
//
// This used to be an unconditional no-op on the claim that "DS depth
// comparison is fixed at less-or-equal" -- checked against libnds's own
// videoGL.h, that is wrong: POLY_DEPTH_TEST_LESS (strictly less) is bit
// value 0, the hardware DEFAULT, and POLY_DEPTH_TEST_EQUAL is a separate,
// opt-in glPolyFmt bit -- there is no combined less-or-equal mode on this
// GPU at all, only these two.
//
// The first fix treated BOTH RenderCompare::Equal and RenderCompare::LessEqual
// as "turn POLY_DEPTH_TEST_EQUAL on". That is correct for Equal -- every call
// site that passes it (RenderLiving.cpp's armor glint, RenderDragon.cpp,
// ItemRenderer.cpp's glint pass) is deliberately asking for "accept only a
// fragment at the exact same depth as what's already there" and always pairs
// it with a LessEqual call right after to switch back. It is NOT correct for
// LessEqual on its own: that value is this codebase's overwhelmingly common
// BASELINE depth mode -- Minecraft.cpp's one-time startup call
// (renderEnable(DepthTest); renderDepthFunc(RenderCompare::LessEqual);,
// mirroring vanilla's GL11.glDepthFunc(GL_LEQUAL)), GuiIngame.cpp's
// resetOverlayGLState()/finishOverlayGLState() bracketing the entire HUD
// pass, GuiContainer.cpp's 3D item-icon depth sort, and every "switch back
// to normal" call after an explicit Equal pass -- none of which mean "stay
// in same-depth-only mode". Mapping LessEqual to POLY_DEPTH_TEST_EQUAL put
// the hardware in strict-equal mode for virtually the whole game, including
// the very first polygon drawn after any depth clear (which needs its depth
// to exactly equal GL_MAX_DEPTH, the clear value, to pass at all -- normal
// geometry never does). Real-hardware symptom: the OptiCraft splash/logo
// screens still displayed (LegacyStartup::run() draws them BEFORE
// Minecraft.cpp's startup block ever calls renderDepthFunc(), so depth test
// wasn't yet in its broken state for them), then the screen went solid black
// the moment the main menu tried to draw -- the panorama and every UI
// element failed this impossible-to-satisfy equal-depth test and never
// reached the colour/blend stage, while the CPU-side game loop kept ticking
// normally (nothing crashed; every fragment was just silently discarded).
//
// Fixed again: only Equal now drives POLY_DEPTH_TEST_EQUAL. LessEqual goes
// back to the hardware default (strictly less), the same behaviour this
// function had before it did anything at all. This reintroduces the
// original, narrower "hearts/food/xp/armor overlay at identical zLevel"
// invisibility this function was first written to fix -- GuiIngame.cpp's
// status-row draws rely on the ambient LessEqual mode alone (no explicit
// Equal bracket) to accept their same-depth overlay quads, and DSi bakes
// that whole row into one static mesh/one draw call, so it cannot toggle
// depth mode mid-draw the way RenderLiving.cpp etc. do around their own
// Equal passes. That narrower, purely cosmetic regression is fixed
// separately and locally in GuiIngame.cpp's dsiRenderPlayerStatusHud()/
// dsiRenderHotbarFrame() (depth test disabled for just those two draws --
// flat same-Z 2D icon rows have no real occlusion to resolve, so correct
// compositing only ever needed submission order plus alpha blending, not
// depth testing at all) rather than reintroducing this function's
// catastrophic whole-scene failure mode to chase it.
void renderDepthFunc(RenderCompare compare)
{
	const bool wantEqual = compare == RenderCompare::Equal;
	if (wantEqual == g_poly.depthTestEqual)
		return;
	g_poly.depthTestEqual = wantEqual;
	markPolyDirty();
}

void renderAlphaFunc(RenderCompare, float reference)
{
	// glAlphaFunc() takes a single 0-31 threshold and always compares as
	// "greater than"; RenderCompare's function is ignored because Minecraft
	// only ever requests alpha-greater-than-threshold (leaf/glass cutouts).
	int threshold = static_cast<int>(reference * 31.0f + 0.5f);
	if (threshold < 0) threshold = 0;
	if (threshold > 31) threshold = 31;
	glAlphaFunc(threshold);
}

void renderCullFace(RenderFace face)
{
	g_poly.cullFace = face; // FrontAndBack has no DS equivalent; treated as Back.
	markPolyDirty();
}

// APPROXIMATED: DS has no per-channel colour write mask; always writes all
// four. Minecraft only ever disables all four together (never a partial
// mask), so this degrades to "do nothing" rather than "wrong".
void renderColorMask(bool, bool, bool, bool)
{
}

// Defined below, near renderTextureSubImageRgba() (the deferred-upload
// mechanism it belongs to); forward-declared here so this function can call
// it. See DsiTexture::pendingUploadFlush's comment for why this exists.
//
// NOTE: this declaration must stay at file (external-linkage) scope, same as
// the real definition below -- it was originally placed a few hundred lines
// up, inside the first anonymous namespace, which gave IT internal linkage
// while the definition below (outside any anonymous namespace) has external
// linkage; two distinct symbols with the same name, so the call below bound
// to the (never-defined) internal one and the real definition went unused --
// caught by the DsiBringup.nds link step: "undefined reference to
// `(anonymous namespace)::dsiFlushPendingUpload(...)'".

// Real cost this avoids: WorldRendererDsi.cpp rebinds /terrain.png after
// every rendered section (its own comment: "Terrain state assumes /terrain.png
// is still bound after each section") -- up to ~18 times a frame for DSi's
// whole resident world, virtually always re-binding the SAME already-bound
// texture. Every one of those was an unconditional glBindTexture() -- a real
// GX-FIFO command write -- for no state change at all. Wii's equivalent path
// already skips this (WiiNativeDraw.cpp's loadTextureIfNeeded(), a memcmp
// against the last-loaded texture object); DSi never had the analogous
// guard. renderDeleteTextures() above keeps g_boundTexture from going stale
// across a delete-then-reuse-the-same-id cycle, so this comparison alone is
// enough to know whether the hardware is already showing this exact texture.
void renderBindTexture(int texture)
{
	const bool alreadyBound = texture > 0 && texture == g_boundTexture;
	g_boundTexture = texture;
	// While texturing is off the hardware is on "no texture" and has to stay
	// there; renderEnable(Texture2D) binds whatever is current by then.
	if (texture > 0 && !alreadyBound && g_texture2DEnabled != 0)
		glBindTexture(0, texture);
}

void renderSetActiveTextureUnit(int textureUnit)
{
	// DS has one texture unit; remembered only so renderSetMultiTextureCoord
	// can tell the lightmap unit apart from the block-texture unit.
	g_lightmapUnit = (textureUnit != 0x84C0) ? textureUnit : -1;
}

void renderSetClientActiveTextureUnit(int)
{
}

// See the "Lightmap-as-vertex-colour" block above.
void renderSetMultiTextureCoord(int textureUnit, float u, float v)
{
	if (textureUnit == g_lightmapUnit || g_lightmapUnit == -1)
		applyLightmapColorAt(u, v);
}

void renderSetLightmapColors(const std::uint32_t* colors, int count)
{
	if (!colors || count <= 0)
	{
		g_lightmapColors.clear();
		g_lightmapSide = 0;
		return;
	}
	g_lightmapColors.assign(colors, colors + count);

	// Computed once here (once per frame -- see updateLightmap()'s call site)
	// instead of once per vertex in lightmapColorAt(), which is what this
	// value exists to avoid. count is always 256 in practice (EntityRenderer.cpp's
	// updateLightmap() hardcodes a 256-entry table), so this loop runs at
	// most 16 times a frame, not 16 times per vertex.
	int side = 0;
	while ((side + 1) * (side + 1) <= count)
		++side;
	g_lightmapSide = (side * side == count) ? side : 0;
}

static void rememberColor(float r, float g, float b)
{
	const auto channel = [](float value) -> std::uint32_t
	{
		return value <= 0.0f ? 0u : value >= 1.0f ? 255u : static_cast<std::uint32_t>(value * 255.0f + 0.5f);
	};
	g_currentRgb = (channel(r) << 16) | (channel(g) << 8) | channel(b);
}

void renderColor4f(float r, float g, float b, float a)
{
	g_poly.alpha31 = static_cast<std::uint8_t>(a * 31.0f + 0.5f);
	markPolyDirty();
	setBaseColor(r, g, b);
	emitLitColor();
	if (g_dsiMenuSession)
		rememberColor(r, g, b);
}

void renderColor3f(float r, float g, float b)
{
	setBaseColor(r, g, b);
	emitLitColor();
	if (g_dsiMenuSession)
		rememberColor(r, g, b);
}

void renderNormal3f(float x, float y, float z)
{
	glNormal3f(x, y, z);
}

void renderGenerateTextures(int count, int* textures)
{
	glGenTextures(count, textures);
	for (int i = 0; i < count; ++i)
		if (DsiTexture* tex = textureSlot(textures[i]))
			*tex = DsiTexture{};
}

void renderDeleteTextures(int count, const int* textures)
{
	flushTexturePatches(); // before any of this memory is freed
	std::vector<int> mutableCopy(textures, textures + count);
	glDeleteTextures(count, mutableCopy.data());
	for (int i = 0; i < count; ++i)
	{
		if (textures[i] > 0 && static_cast<std::size_t>(textures[i]) < g_textures.size())
			g_textures[textures[i]] = DsiTexture{};
		dsiMenuTextureChanged(textures[i]);
		// A deleted name can be handed back out by a later glGenTextures()
		// (mob-skin eviction -- releaseTexturesWithPrefix() -- does exactly
		// this: delete now, lazily re-upload a DIFFERENT image under the
		// same reused id later). renderBindTexture()'s own dedup guard below
		// compares against this value; leaving it pointing at a deleted id
		// would make that guard wrongly skip the real glBindTexture() call
		// the first time that reused id is bound again, rendering with
		// whatever texture the hardware still happened to have loaded.
		if (textures[i] > 0 && textures[i] == g_boundTexture)
			g_boundTexture = 0;
	}
}

// The actual GPU re-upload half of a sub-image patch -- see DsiTexture::
// pendingUploadFlush's own comment for why this is now separated from the
// cheap CPU-side patch below and deferred to the texture's next real bind
// instead of running once per renderTextureSubImageRgba() call.
void renderTextureSubImageRgba(int level, int x, int y, int width, int height, const void* pixels)
{
	if (level != 0)
		return;

	DsiTexture* tex = textureSlot(g_boundTexture);
	if (!tex || !tex->allocated || !pixels)
		return;
	if (x < 0 || y < 0 || width <= 0 || height <= 0 || x + width > tex->width || y + height > tex->height)
		return;

	std::uint16_t* base = static_cast<std::uint16_t*>(glGetTexturePointer(g_boundTexture));
	if (!base)
		return;
	const std::uint8_t* src = static_cast<const std::uint8_t*>(pixels);

	// One finished row at a time, staged for the next vertical blank (see
	// g_patchArena). Static: the main stack is the 16 KB DTCM.
	static std::uint16_t rowWords[256];
	if (width > 256)
		return;

	if (!tex->paletted)
	{
		for (int row = 0; row < height; ++row)
		{
			convertRgba8ToDs(src + static_cast<std::size_t>(row) * width * 4, rowWords, width);
			queueTextureWords(base + static_cast<std::size_t>(y + row) * tex->width + x, rowWords, width);
		}
		return;
	}

	// Paletted: map the patch onto the palette the full upload established,
	// growing it while it has room and snapping to the nearest entry after.
	std::vector<std::uint16_t>& palette = tex->stablePalette;
	if (palette.empty() || tex->stableQuantShift < 0)
		return;
	g_colorIndexMap.clear();
	for (std::size_t i = 1; i < palette.size(); ++i)
		g_colorIndexMap.put(palette[i], static_cast<std::uint8_t>(i));
	const std::size_t paletteSizeBefore = palette.size();

	// Two 8-bit indices share each 16-bit word of texture memory, so a patch
	// that does not start and end on a word boundary has to merge with what
	// is already there; that rare case writes immediately.
	const bool wordAligned = (x & 1) == 0 && (width & 1) == 0;
	if (!wordAligned)
		flushTexturePatches();

	for (int row = 0; row < height; ++row)
	{
		const std::uint8_t* srcRow = src + static_cast<std::size_t>(row) * width * 4;
		const std::size_t rowOffset = static_cast<std::size_t>(y + row) * tex->width + x;
		static std::uint8_t rowIndices[256];
		for (int col = 0; col < width; ++col)
		{
			int index = 0;
			std::uint16_t color15;
			if (quantizeTexel(srcRow + col * 4, x + col, y + row, tex->stableQuantShift, color15))
			{
				index = g_colorIndexMap.find(color15);
				if (index < 0)
				{
					if (palette.size() < 256)
					{
						index = static_cast<int>(palette.size());
						palette.push_back(color15);
					}
					else
					{
						index = nearestPaletteIndex(palette, color15);
					}
					g_colorIndexMap.put(color15, static_cast<std::uint8_t>(index));
				}
			}
			rowIndices[col] = static_cast<std::uint8_t>(index);
		}

		if (wordAligned)
		{
			for (int col = 0; col < width; col += 2)
				rowWords[col / 2] = static_cast<std::uint16_t>(rowIndices[col] | (rowIndices[col + 1] << 8));
			queueTextureWords(base + (rowOffset >> 1), rowWords, width / 2);
		}
		else
		{
			TextureVramWriteScope unlock;
			for (int col = 0; col < width; ++col)
			{
				const std::size_t offset = rowOffset + col;
				std::uint16_t* cell = base + (offset >> 1);
				*cell = (offset & 1) ? static_cast<std::uint16_t>((*cell & 0x00FF) | (rowIndices[col] << 8))
				                     : static_cast<std::uint16_t>((*cell & 0xFF00) | rowIndices[col]);
			}
		}
	}

	if (palette.size() != paletteSizeBefore)
	{
		glBindTexture(0, g_boundTexture);
		uploadPalette(palette);
	}
}

void renderTextureImageRgba(int level, int width, int height, const void* pixels)
{
	if (level != 0)
		return; // See the mip-level note above.

	DsiTexture* tex = textureSlot(g_boundTexture);
	if (!tex)
		return;

	tex->width = width;
	tex->height = height;
	tex->allocated = uploadTexture(g_boundTexture, *tex, static_cast<const std::uint8_t*>(pixels));
}

// Real-hardware symptom this fixes: once the panorama texture upload above
// started actually succeeding, the main menu collapsed to roughly one
// redraw every few seconds, with a white line visibly "climbing" the
// screen as each one happened. legacyDrawPanorama() calls this every
// single frame with the same fixed arguments (true, false, true) purely to
// (re-)apply wrap/clamp -- but this used to call the full uploadTexture()
// (CPU RGBA->DS pixel-format conversion over every pixel, then a real
// glTexImage2D VRAM DMA of the whole texture) on every one of those calls.
// While the panorama upload was still silently failing (before the fix
// above), that cost nothing: glTexImageNtr2D() rejects a non-power-of-two
// size in its first few instructions, before touching VRAM. Once it
// started succeeding, "every frame" became "one full texture reupload to
// VRAM every frame" -- for a background image, not a 2-frame animated
// tile -- which is exactly the kind of sustained VRAM bus traffic that
// would visibly race the display controller's own scanout of that same
// VRAM bank, matching the reported "line climbing the screen" artifact.
//
// Wrap mode is a texture FORMAT FLAG (GL_TEXTURE_WRAP_S/T, set via
// glTexParameter() below), not pixel data -- libnds's glTexParameter()
// (nds/arm9/video/videoGL.c) rewrites a few bits of the active texture's
// already-uploaded format register, no VRAM write at all. It keeps the bits
// under 0x1FF0FFFF and replaces the rest, so GL_TEXTURE_COLOR0_TRANSPARENT
// (bit 29) is lost unless it is passed again: every call here passes it for
// a paletted texture, or colour 0 (its see-through pixels) draws black. So re-applying
// wrap mode every frame never needed a reupload in the first place; it
// only reupload-ed because uploadTexture() bundled both operations
// together. "blur" is tracked in DsiTexture but never turned into a GPU
// parameter bit anywhere in this file (bilinear filtering isn't wired up
// on this backend yet), so there is nothing to reapply for it here either.
// ---------------------------------------------------------------------------
// Streamed upload: a texture arrives one RGBA8 scanline at a time (straight
// from the PNG decoder) and goes directly into its VRAM allocation. Nothing
// the size of the image ever exists in main RAM. See RenderEngine.cpp's
// loadTextureStreamInto() for the caller.
// ---------------------------------------------------------------------------
namespace
{
struct TextureStream
{
	int name = 0;
	DsiTexture* tex = nullptr;
	std::uint16_t* dst = nullptr;
	int quantShift = 0;
	bool paletted = false;
	bool overflow = false;
	bool active = false;
};
TextureStream g_textureStream;
}

void dsiFlushTexturePatches()
{
	flushTexturePatches();
}

bool dsiTextureStreamBegin(int texture, int width, int height, bool blur, bool clamp, bool highPrecision, int quantShift)
{
	flushTexturePatches(); // staged patches must not land on reallocated memory
	g_textureStream = TextureStream{};
	if (width <= 0 || height <= 0 || (width & 1) != 0)
		return false;

	renderBindTexture(texture);
	DsiTexture* tex = textureSlot(texture);
	if (!tex)
		return false;

	int param = 0;
	if (!clamp)
		param |= GL_TEXTURE_WRAP_S | GL_TEXTURE_WRAP_T;

	// A retry of the same paletted image at a coarser quantShift reuses the
	// allocation the first attempt made.
	const bool reuse = quantShift > 0 && tex->allocated && tex->paletted &&
		tex->width == width && tex->height == height;

	tex->width = width;
	tex->height = height;
	tex->blur = blur;
	tex->clamp = clamp;
	tex->forceHighPrecision = highPrecision;
	tex->stablePalette.clear();
	tex->stableQuantShift = -1;

	bool paletted = !highPrecision;
	if (!reuse)
	{
		tex->allocated = false;
		glBindTexture(0, texture);
		if (!paletted)
		{
			glColorTableNtr(0, nullptr);
			if (!glTexImage2D(0, 0, GL_RGBA, width, height, 0, param, nullptr))
				paletted = true; // no room for 2 bytes/texel; try 1
		}
		if (paletted &&
			!glTexImage2D(0, 0, GL_RGB256, width, height, 0, param | GL_TEXTURE_COLOR0_TRANSPARENT, nullptr))
		{
			MC_LOG_WARN("dsi", "streamed upload rejected: %dx%d, GPU out of texture VRAM space, id=%d\n",
				width, height, texture);
			return false;
		}
		glTexParameter(0, param | (paletted ? GL_TEXTURE_COLOR0_TRANSPARENT : 0));
	}

	g_textureStream.name = texture;
	g_textureStream.tex = tex;
	g_textureStream.dst = static_cast<std::uint16_t*>(glGetTexturePointer(texture));
	g_textureStream.quantShift = quantShift;
	g_textureStream.paletted = paletted;
	g_textureStream.active = g_textureStream.dst != nullptr;
	tex->paletted = paletted;
	tex->allocated = g_textureStream.active; // texture memory exists from here on
	if (paletted)
	{
		tex->stablePalette.reserve(256);
		tex->stablePalette.push_back(0);
		g_colorIndexMap.clear();
	}
	return g_textureStream.active;
}

void dsiTextureStreamRow(int y, const unsigned char* rgba)
{
	TextureStream& st = g_textureStream;
	if (!st.active || st.overflow || y < 0 || y >= st.tex->height)
		return;

	// Rows are staged like sub-image patches (see g_patchArena) instead of
	// being written one by one: a texture loaded during play would otherwise
	// take the banks away from the 3D engine once per row.
	const int width = st.tex->width;
	static std::uint16_t rowWords[512];
	if (width > 512)
		return;
	if (!st.paletted)
	{
		convertRgba8ToDs(rgba, rowWords, width);
		queueTextureWords(st.dst + static_cast<std::size_t>(y) * width, rowWords, width);
		return;
	}

	std::vector<std::uint16_t>& palette = st.tex->stablePalette;
	std::uint16_t* out = st.dst + static_cast<std::size_t>(y) * (width / 2);
	for (int x = 0; x < width; x += 2)
	{
		unsigned pair[2];
		for (int k = 0; k < 2; ++k)
		{
			pair[k] = 0;
			std::uint16_t color15;
			if (!quantizeTexel(rgba + (x + k) * 4, x + k, y, st.quantShift, color15))
				continue;
			int index = g_colorIndexMap.find(color15);
			if (index < 0)
			{
				if (palette.size() >= 256)
				{
					st.overflow = true;
					return;
				}
				index = static_cast<int>(palette.size());
				g_colorIndexMap.put(color15, static_cast<std::uint8_t>(index));
				palette.push_back(color15);
			}
			pair[k] = static_cast<unsigned>(index);
		}
		rowWords[x / 2] = static_cast<std::uint16_t>(pair[0] | (pair[1] << 8));
	}
	queueTextureWords(out, rowWords, width / 2);
}

// 1 = uploaded, 0 = failed, -1 = more than 255 colours at this quantShift:
// decode the image again with quantShift + 1.
int dsiTextureStreamEnd()
{
	TextureStream& st = g_textureStream;
	if (!st.active)
		return 0;
	st.active = false;
	if (!st.paletted)
		return 1;
	if (st.overflow)
		return st.quantShift < 4 ? -1 : 0;

	glBindTexture(0, st.name);
	if (!uploadPalette(st.tex->stablePalette))
	{
		MC_LOG_WARN("dsi", "streamed upload's colour table rejected: %dx%d, %u colours, palette VRAM exhausted\n",
			st.tex->width, st.tex->height, (unsigned)st.tex->stablePalette.size());
		st.tex->allocated = false;
		return 0;
	}
	st.tex->stableQuantShift = st.quantShift;
	return 1;
}

void renderTextureParameters(bool blur, bool, bool clamp)
{
	if (DsiTexture* tex = textureSlot(g_boundTexture))
	{
		tex->blur = blur;
		tex->clamp = clamp;
		if (tex->allocated)
		{
			int param = 0;
			if (!tex->clamp)
				param |= GL_TEXTURE_WRAP_S | GL_TEXTURE_WRAP_T;
			if (tex->paletted)
				param |= GL_TEXTURE_COLOR0_TRANSPARENT;
			glBindTexture(0, g_boundTexture);
			glTexParameter(0, param);
		}
	}
}

int renderGetMaxAnisotropy() { return 1; } // No anisotropic filtering on this hardware.
int renderGetMaxSamples() { return 1; }    // No MSAA on this hardware.

bool renderTextureBeginUpload(int texture, int width, int height, int, bool blur, bool clamp, bool, bool highPrecision)
{
	renderBindTexture(texture);
	DsiTexture* tex = textureSlot(texture);
	if (!tex)
		return false;
	dsiMenuTextureChanged(texture);
	tex->width = width;
	tex->height = height;
	tex->blur = blur;
	tex->clamp = clamp;
	tex->forceHighPrecision = highPrecision;
	return true;
}

bool renderTextureIsValid(int texture)
{
	DsiTexture* tex = textureSlot(texture);
	return tex && tex->allocated;
}

void renderResetResources()
{
	flushTexturePatches();
	glResetTextures();
	g_textures.clear();
	g_boundTexture = 0;
}

// APPROXIMATED -- see the fog comment block above; only colour is forwarded
// for now, not the density table.
void renderFogf(RenderFogParameter parameter, float value)
{
	switch (parameter)
	{
		case RenderFogParameter::Density: g_fogDensity = value; break;
		case RenderFogParameter::Start:   g_fogStart = value; break;
		case RenderFogParameter::End:     g_fogEnd = value; break;
		default: break;
	}
}

void renderFogi(RenderFogParameter, RenderFogMode)
{
	// DS fog has no exp/exp2/linear mode switch -- it is whatever shape the
	// density table encodes. See the fog comment block above.
}

void renderFogColor(const float* values)
{
	const auto toChannel = [](float v) -> std::uint8_t
	{
		if (v < 0.0f) v = 0.0f;
		if (v > 1.0f) v = 1.0f;
		return static_cast<std::uint8_t>(v * 31.0f + 0.5f);
	};
	glFogColor(toChannel(values[0]), toChannel(values[1]), toChannel(values[2]), 31);
}

// APPROXIMATED: DS lighting is direction-only (no positional/attenuated
// lights) and takes one packed colour per light, not separate ambient/
// diffuse/specular terms -- see the glLight() doc in videoGL.h. Diffuse is
// forwarded as that colour since it is the dominant visual term for the flat-
// shaded blocky lighting Minecraft's console ports already use elsewhere;
// ambient/specular/position are accepted but not separately representable.
void renderLightfv(int lightIndex, RenderLightParameter parameter, const float* values)
{
	if (lightIndex != 0 && lightIndex != 1)
		return;

	if (parameter == RenderLightParameter::Diffuse)
	{
		const rgb color = RGB15(
			static_cast<int>(values[0] * 31.0f),
			static_cast<int>(values[1] * 31.0f),
			static_cast<int>(values[2] * 31.0f));
		// Same dedup shape as renderColorMaterial()'s own glMaterialf guard
		// just above: this function's only caller, RenderHelper::
		// enableStandardItemLighting(), passes the same cached, lazily-
		// computed light0Diffuse/light1Diffuse every single time it runs
		// (at least once a frame for as long as anything lit is on screen),
		// and nothing else anywhere in this codebase ever calls this with a
		// different colour for either light index. A real glLight() past
		// the first call per index is pure repetition.
		static rgb s_dsiLastLightColor[2] = {0xFFFFu, 0xFFFFu}; // sentinel: no valid RGB15 is all-1s
		if (s_dsiLastLightColor[lightIndex] == color)
			return;
		s_dsiLastLightColor[lightIndex] = color;
		// Direction defaults to "straight down" until a Position update
		// supplies a real one; good enough for a first pass on top-down
		// block lighting.
		glLight(lightIndex, color, 0, floattov10(-1.0f), 0);
	}
}

void renderLightModelAmbient(const float*)
{
	// No global ambient term on this hardware's fixed lighting model.
}

void renderColorMaterial(RenderFace, RenderColorMaterialMode mode)
{
	// DS materials are set with glMaterialf() per material type, not toggled
	// on/off per face the way desktop GL_COLOR_MATERIAL is, so this was left
	// a no-op rather than a guess -- but that no-op had a real consequence
	// this round's real-hardware report traced down: glMaterialf() is never
	// called ANYWHERE else in this codebase either, and libnds's own
	// glMaterialf() (videoGL.c) only ever writes GFX_DIFFUSE_AMBIENT /
	// GFX_SPECULAR_EMISSION when called -- its static diffuse_ambient/
	// specular_emission locals both start at 0, and the hardware register is
	// left untouched (at the GPU's own true zero) otherwise. RenderHelper.cpp's
	// enableStandardItemLighting() -- shared by every entity (RenderLiving),
	// the held item (ItemRenderer), and every GUI item/block icon
	// (GuiContainer/GuiInventory/GuiEnchantment/...) -- turns Light0/Light1 on
	// and calls exactly this function expecting it to establish SOME usable
	// material, the role glColorMaterial(..., GL_AMBIENT_AND_DIFFUSE) plays on
	// desktop. Left a pure no-op, material diffuse AND ambient stayed at zero
	// for the whole session: Emission (also never set) + Ambient_light*0 +
	// Diffuse_light*0*max(N.L,0) = 0,0,0 regardless of the light colours
	// RenderHelper.cpp computes or the vertex/texture colour underneath --
	// every lit draw this mechanism touches came out solid black. Matches
	// exactly: mobs in-world, the held item, and GUI item/block icons all
	// share this one lighting path, and nothing else that draws (terrain,
	// particles, text) ever enables Light0/Light1 at all.
	//
	// Fix: set the material to white on the one mode this engine actually
	// uses this way (AmbientAndDiffuse). White makes the material a no-op
	// multiplier -- the closest this hardware has to "let the light colour
	// and vertex/texture colour through unscaled", not pixel-identical to
	// desktop's per-vertex-colour-tracking GL_COLOR_MATERIAL, but turns
	// "always black" into actually shaded and visible, which is what every
	// caller here needs. RenderColorMaterialMode::Ambient (EntityRenderer.cpp's
	// fogMode==999 lava/suffocation overlay) does not enable Light0/Light1 at
	// all, so it is left alone rather than guessed at.
	//
	// Same dedup shape as g_boundTexture/g_texture2DEnabled/g_fogEnabled
	// above: RenderHelper::enableStandardItemLighting() -- the only caller
	// that ever reaches this with AmbientAndDiffuse -- runs at least once a
	// frame for as long as anything lit is on screen (world entities, the
	// held item, an open inventory/container/enchanting/stats/achievements
	// screen), every single one issuing this exact same white value with no
	// other call anywhere in this codebase ever writing a different one. A
	// real glMaterialf() past the first call is pure repetition.
	static bool s_dsiMaterialIsWhite = false;
	if (mode == RenderColorMaterialMode::AmbientAndDiffuse && !s_dsiMaterialIsWhite)
	{
		glMaterialf(GL_AMBIENT_AND_DIFFUSE, RGB15(31, 31, 31));
		s_dsiMaterialIsWhite = true;
	}
}

void renderShadeModel(RenderShadeModel model)
{
	g_poly.shade = model;
	markPolyDirty();
}

void renderClear(unsigned int mask)
{
	// libnds clears both colour and depth every frame as part of the render
	// pipeline itself (there is no separate "clear now" call); RenderClearMask
	// bits are accepted for API parity but the actual clearing happens via
	// renderClearColor()/renderClearDepth() below, applied at the next
	// glFlush(). Reject nothing: a caller clearing only Depth or only Color on
	// this hardware still gets both, which is a behavior difference worth
	// knowing about once something visible needs just one of them cleared.
	//
	// CONFIRMED real-hardware consequence (traced this round): EntityRenderer.cpp
	// calls renderClear(Depth) between drawing the world/HUD and drawing the
	// current GuiScreen, on every other backend genuinely resetting the depth
	// buffer there so the screen is never occluded by that same frame's 3D
	// geometry. On this backend that call does nothing -- the whole frame's
	// world+HUD+screen geometry shares ONE depth buffer pass, cleared only
	// once, at the next glFlush(). There is no cheap mid-frame "clear now" on
	// this GPU (the rear-plane/clear values apply once, at frame start) -- a
	// real fix would need a manual full-viewport depth-only quad draw here
	// (write depth, disable colour write) instead of trusting this no-op.
	//
	// GuiIngame.cpp's hotbar item icons staying visible over the pause menu/
	// creative inventory drawn afterward was SUSPECTED to be exactly this
	// (icons write depth with the test on, never cleared, screen's own redraw
	// fails against it) -- but bracketing the icon loop with renderEnable/
	// renderDisable(DepthTest) the way GuiContainer.cpp does for the same
	// class of draw was confirmed by the user to change nothing, and tracing
	// why found renderEnable/renderDisable(DepthTest) and renderDepthFunc()
	// are BOTH unconditional no-ops on this backend (opaque polygons always
	// depth-test at a fixed less-or-equal comparison; see those functions'
	// own comments) -- so DepthTest was never actually toggled by that fix in
	// the first place, on or off. This no-op clear is still real and still
	// worth knowing about for whatever the actual mechanism turns out to be,
	// but is NOT confirmed to be that mechanism for the hotbar case
	// specifically; see GuiIngame.cpp's own comment for the current best lead
	// (a Z-value mismatch between the icon's 3D geometry and the screen's
	// flat 2D overlay, not a depth-STATE leak).
	(void)mask;
}

void renderFinishGpu()
{
	// glFlush() below is already the synchronization point (it waits for
	// vblank); nothing extra to force here.
}

void renderSubmitFrame()
{
	// See RenderAPI.h's own doc comment on this function: DS has no
	// asynchronous present to kick off early, so this is a no-op and the
	// caller's own swap (glFlush()) remains the real synchronization point.
}

// ASSUMED (real-hardware report: in-world sky renders solid black instead of
// the expected day-sky blue; needs confirmation like everything else tagged
// ASSUMED in this file). Root cause traced by reading, not by a hardware
// probe -- not yet independently confirmed by a real-hardware A/B test.
//
// This backend's caller (EntityRenderer.cpp's updateFogColor(), shared,
// vanilla, cross-platform code -- not DSi-specific) calls this every frame
// as `renderClearColor(fogColorRed, fogColorGreen, fogColorBlue, 0.0f)`:
// alpha is ALWAYS 0. On every other backend that is harmless -- clear-colour
// alpha is not part of what ends up on screen, since each of those is
// either a single-layer framebuffer or otherwise ignores it. It is NOT
// harmless here: glClearColor()'s alpha sets the DS 3D engine's REAR-PLANE
// alpha (GFX_CLEAR_COLOR, nds/arm9/video.h), and the rear plane is what the
// hardware shows wherever no polygon was actually drawn -- exactly the open
// sky above the world once render distance is >=2 and RenderGlobal::
// renderSky()'s dome mesh is skipped (see that function's own
// `renderDistance < 2` gate; DSi inherits PS2's PLATFORM_DEFAULT_RENDER_
// DISTANCE=3, so that dome is never drawn on this platform -- the "sky" the
// player sees the rest of the time really is just this rear plane). Engine
// A composites that alpha against whatever 2D background layer sits behind
// the 3D layer, and dsiEnsureEarlyVideo() (DsiEarlyVideo.cpp) never sets one
// up for the top/main screen (MODE_0_3D, no bgInit() call) -- the exact same
// "nothing to composite against" gap that same file's own comment already
// documents for why the BOTTOM screen reads flat black. An alpha-0 rear
// plane compositing against nothing very plausibly falls through to that
// same hardware black, regardless of what colour was requested -- matching
// the report exactly (grass/trees/water still show correctly, since those
// are real opaque polygons with their own alpha, untouched by this).
//
// dsiEnsureEarlyVideo()'s own one-time startup clear
// (`glClearColor(0, 0, 0, 31)`) already uses a real alpha (31, opaque) for
// exactly this reason, which is what this fix makes every frame's clear
// consistent with: DSi's rear plane has nothing behind it to ever
// legitimately blend with, so it should always be fully opaque regardless
// of what alpha a cross-platform caller happens to pass in.
void renderClearColor(float r, float g, float b, float a)
{
	(void)a;
	const auto toChannel = [](float v) -> std::uint8_t
	{
		if (v < 0.0f) v = 0.0f;
		if (v > 1.0f) v = 1.0f;
		return static_cast<std::uint8_t>(v * 31.0f + 0.5f);
	};
	glClearColor(toChannel(r), toChannel(g), toChannel(b), 31);
}

void renderClearDepth(double depth)
{
	if (depth < 0.0) depth = 0.0;
	if (depth > 1.0) depth = 1.0;
	glClearDepth(static_cast<fixed12d3>(depth * GL_MAX_DEPTH));
}

void renderPolygonOffset(float, float)
{
	// No polygon-offset-fill equivalent on this hardware's rasterizer.
}

void renderLineWidth(float)
{
	// DS lines are always 1 pixel wide; no width control exists.
}

void renderViewport(int x, int y, int width, int height)
{
	glViewport(static_cast<std::uint8_t>(x), static_cast<std::uint8_t>(y),
	           static_cast<std::uint8_t>(x + width - 1), static_cast<std::uint8_t>(y + height - 1));
}

void renderGetViewport(int* values)
{
	// glGetInt(GL_GET_VIEWPORT, ...) is a wider libnds call libnds exposes
	// for GFX_VIEWPORT read-back; not wired up because nothing in the shared
	// engine currently calls renderGetViewport() outside of screenshot code
	// this backend does not implement (PLATFORM_FRAMEBUFFER_READBACK is 0 for
	// DSi -- see PlatformConfig.h). Returns 0s rather than uninitialised
	// memory if that changes.
	values[0] = values[1] = values[2] = values[3] = 0;
}

void renderGetMatrix(RenderMatrixQuery query, float* values)
{
	GL_GET_ENUM which = GL_GET_MATRIX_POSITION;
	switch (query)
	{
		case RenderMatrixQuery::ModelView:  which = GL_GET_MATRIX_POSITION; break;
		case RenderMatrixQuery::Projection: which = GL_GET_MATRIX_PROJECTION; break;
		case RenderMatrixQuery::Texture:    which = GL_GET_MATRIX_POSITION; break; // No texture-matrix readback on this hardware.
	}
	int fixed[16];
	glGetFixed(which, fixed);
	for (int i = 0; i < 16; ++i)
		values[i] = static_cast<float>(fixed[i]) / (1 << 12); // f32 -> float
}

const unsigned char* renderGetString(RenderStringQuery query)
{
	switch (query)
	{
		case RenderStringQuery::Vendor:   return reinterpret_cast<const unsigned char*>("Nintendo");
		case RenderStringQuery::Renderer: return reinterpret_cast<const unsigned char*>("DS/DSi 3D engine (BlocksDS libnds)");
		case RenderStringQuery::Version:  return reinterpret_cast<const unsigned char*>("1.0 DSi");
		case RenderStringQuery::Extensions: return reinterpret_cast<const unsigned char*>("");
	}
	return reinterpret_cast<const unsigned char*>("");
}

bool renderSupportsFeature(RenderFeature feature)
{
	switch (feature)
	{
		// Real-hardware bug found this round, likely contributing to the
		// "blocks show a flat colour, no texture detail" reports: this used
		// to claim Mipmaps support because glTexImageNtr2D() (the libnds
		// function) CAN take mip levels -- but nothing in this file actually
		// wires that up. renderTextureBeginUpload()'s nativeMaxLevel argument
		// is unnamed/ignored, uploadTexture()'s glTexImage2D() calls never
		// set any mip-count bit in their param, and renderTextureImageRgba()
		// explicitly drops every call with level != 0. Claiming support here
		// is what made Config::getMipmapLevel() return a real nonzero level
		// at all: DSi has no PLATFORM_DEFAULT_MIPMAP_LEVEL override of its
		// own (see PlatformGameTuning.h's `#if PLATFORM_PS2 || PLATFORM_DSI`
		// block), so it silently inherited PS2's default of 2 -- a value
		// that only makes sense on PS2's real native mip-level upload path.
		// On DSi that default did two things, both bad: RenderEngine.cpp
		// spent real CPU building a 2-level downsampled mip chain for
		// terrain.png/gui/items.png on every load, for levels this backend
		// then throws away unread (wasted work, not what the user asked to
		// optimize but exactly that kind of cost); and it left the DS GPU's
		// texture object configured with size/format bytes computed off an
		// unfulfilled multi-level expectation instead of the single flat
		// level this backend actually uploads, which is the kind of
		// mismatch that produces wrong/flat-looking sampled colour, not
		// missing geometry or a crash -- consistent with what was reported.
		// Reporting no support here makes Config::getMipmapLevel() return 0
		// on DSi regardless of the inherited default, the honest answer
		// until mip levels are genuinely uploaded here.
		case RenderFeature::Mipmaps: return false;
		default: return false; // No fancy fog distance, occlusion queries, anisotropic filtering or MSAA.
	}
}

unsigned int renderGetError()
{
	return 0; // libnds's GL wrapper has no glGetError()-equivalent to forward.
}

void renderFogHint(RenderHintMode)
{
	// No fastest/nicest fog quality switch on this hardware.
}

// The bottom-screen menus follow the model-view matrix in software (see
// BottomScreenMenu.h): the hardware's cannot be read back cheaply.
static bool g_matrixModeIsModelView = true;
static inline bool menuFollowsMatrix() { return g_dsiMenuSession && g_matrixModeIsModelView; }

void renderMatrixMode(RenderMatrixMode mode)
{
	g_matrixModeIsModelView = mode == RenderMatrixMode::ModelView;
	switch (mode)
	{
		case RenderMatrixMode::ModelView:  glMatrixMode(GL_MODELVIEW); break;
		case RenderMatrixMode::Projection: glMatrixMode(GL_PROJECTION); break;
		case RenderMatrixMode::Texture:    glMatrixMode(GL_TEXTURE); break;
	}
}

void renderLoadIdentity()
{
	glLoadIdentity();
	if (menuFollowsMatrix())
		dsiMenuCaptureMatrix(DsiMenuMatrixOp::Identity, 0, 0, 0, 0);
}
void renderPushMatrix()
{
	glPushMatrix();
	if (menuFollowsMatrix())
		dsiMenuCaptureMatrix(DsiMenuMatrixOp::Push, 0, 0, 0, 0);
}
// glPopMatrix() takes a count (how many matrices to pop); RenderAPI.h's
// renderPopMatrix() always pops exactly one, matching every call site in the
// shared engine, which always pairs one renderPushMatrix() with one
// renderPopMatrix().
void renderPopMatrix()
{
	glPopMatrix(1);
	if (menuFollowsMatrix())
		dsiMenuCaptureMatrix(DsiMenuMatrixOp::Pop, 0, 0, 0, 0);
}
void renderTranslate(float x, float y, float z)
{
	glTranslatef(x, y, z);
	if (menuFollowsMatrix())
		dsiMenuCaptureMatrix(DsiMenuMatrixOp::Translate, x, y, z, 0);
}
void renderRotate(float angle, float x, float y, float z)
{
	glRotatef(angle, x, y, z);
	if (menuFollowsMatrix())
		dsiMenuCaptureMatrix(DsiMenuMatrixOp::Rotate, x, y, z, angle);
}
void renderScale(float x, float y, float z)
{
	glScalef(x, y, z);
	if (menuFollowsMatrix())
		dsiMenuCaptureMatrix(DsiMenuMatrixOp::Scale, x, y, z, 0);
}
void renderScaleDouble(double x, double y, double z)
{
	renderScale(static_cast<float>(x), static_cast<float>(y), static_cast<float>(z));
}
void renderFrustum(double left, double right, double bottom, double top, double nearValue, double farValue)
{
	glFrustumf32(floattof32((float)left), floattof32((float)right), floattof32((float)bottom),
	             floattof32((float)top), floattof32((float)nearValue), floattof32((float)farValue));
}
void renderOrtho(double left, double right, double bottom, double top, double nearValue, double farValue)
{
	glOrthof32(floattof32((float)left), floattof32((float)right), floattof32((float)bottom),
	           floattof32((float)top), floattof32((float)nearValue), floattof32((float)farValue));
}

bool renderCopyFramebufferToBoundTexture(int, int, int, int)
{
	// No framebuffer-to-texture copy path implemented yet; nothing in the
	// shared engine calls this unless a backend advertises support for it
	// through renderSupportsFeature(), which this one does not.
	return false;
}

void renderSetLegacyPresentationGamma(bool)
{
	// See the doc comment on this function in RenderAPI.h: Wii maps it to a
	// GX copy gamma, PS2 to its LUT fallback. Neither has an equivalent wired
	// up here yet; the DS 3D engine's own gamma/brightness fade registers
	// (see nds/arm9/video.h) are the place to add it if the Legacy Look
	// preset needs it later.
}

#endif // DSI_PLATFORM

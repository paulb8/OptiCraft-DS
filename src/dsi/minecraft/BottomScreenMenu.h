#pragma once

// Menus on the DS's bottom screen. While a screen is being drawn, what it
// draws -- flat and textured rectangles, text -- is written down instead of
// being sent to the 3D engine, and the bottom screen's picture
// (BottomScreenHud.h) is brought up to date from that list at vertical blank,
// only where the list differs from what is shown. A screen needs no code of
// its own for this: whatever goes through the Tessellator as quads that are
// still upright rectangles after the model-view matrix arrives here. What is
// rotated, or drawn in perspective (an item shown as a block), is left out.
//
// The stylus then touches the menu itself (dsiUpdateBottomMenuTouch() in
// InputBackend_DSI.cpp), and the top screen keeps the view.

#include <cstdint>

struct RenderInterleavedMesh;

// ---- the game ----------------------------------------------------------------

// Everything drawn from here to dsiMenuCaptureEnd() belongs to the bottom
// screen. `screen` tells one screen from the next; `fontTexture` is the font
// sheet text is drawn from.
void dsiMenuCaptureBegin(const void* screen, int fontTexture);
void dsiMenuCaptureEnd();

// While one of these lives, drawing goes to the top screen as usual: for the
// part of a screen that belongs to the view (the title screen's logo).
struct DsiMenuCapturePause
{
	DsiMenuCapturePause();
	~DsiMenuCapturePause();

private:
	bool wasCapturing;
};

// ---- the render backend (RenderAPI_DSI.cpp) ----------------------------------

extern bool g_dsiMenuSession;   // between Begin and End: matrix changes are followed
extern bool g_dsiMenuCapturing; // ... and not paused: draws are taken

enum class DsiMenuMatrixOp { Push, Pop, Identity, Translate, Scale, Rotate };
// Translate and Scale: (x, y). Rotate: (x, y, z, degrees).
void dsiMenuCaptureMatrix(DsiMenuMatrixOp op, float x, float y, float z, float angle);

// `texture` 0: untextured. `rgb` (0xRRGGBB) and `alpha31` are what a mesh
// without colours of its own is drawn in.
void dsiMenuCaptureMesh(const RenderInterleavedMesh& mesh, int texture, int textureWidth, int textureHeight,
	std::uint32_t rgb, int alpha31);

// The texture's image is gone or replaced.
void dsiMenuTextureChanged(int texture);

// ---- the bottom screen (BottomScreenHud.cpp) ---------------------------------

// A menu was drawn since the last flush.
bool dsiMenuTakeFrame();
// The screen the menu drawn last belongs to.
const void* dsiMenuScreen();
// Call once, before the first flush.
void dsiMenuInit();
// The picture was cleared.
void dsiMenuForget();
// Draws what differs. At vertical blank: it reads texture memory.
void dsiMenuFlush();
// How much of the picture the next flush redraws, in sixteenths.
int dsiMenuDirtySixteenths();

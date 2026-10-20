#include "GuiErrorScreen.h"
#include "GuiButton.h"
#include "FontRenderer.h"

#include "platform/Diagnostics.h"
#if defined(DSI_PLATFORM)
#include "GuiMainMenu.h"
#include "Minecraft.h"
#endif

GuiErrorScreen::GuiErrorScreen()
	: field_28098_a(0)
{
}

void GuiErrorScreen::updateScreen()
{
	field_28098_a++;
}

void GuiErrorScreen::initGui()
{
#if defined(DSI_PLATFORM)
	// By the time this screen is up the world has been let go of and its
	// memory is free again (Minecraft::freeMemoryForCrash()): the game can
	// carry on from the title screen, there is nothing to restart.
	controlList.push_back(new GuiButton(0, width / 2 - 100, height - 44, "Title Screen"));
#endif
}

void GuiErrorScreen::actionPerformed(GuiButton *guibutton)
{
#if defined(DSI_PLATFORM)
	if (guibutton->id == 0)
		mc->displayGuiScreen(new GuiMainMenu());
#else
	(void)guibutton;
#endif
}

void GuiErrorScreen::keyTyped(char_t c, int_t i)
{
}

void GuiErrorScreen::drawScreen(int_t i, int_t j, float_t f)
{
	drawDefaultBackground();
#if defined(DSI_PLATFORM)
	// Its own words: the others are about Java and web browsers, and are laid
	// out for a screen 320 wide.
	drawCenteredString(fontRenderer, "Out of memory!", width / 2, 20, 0xffffff);
	drawCenteredString(fontRenderer, "This part of the world needs more", width / 2, 48, 0xa0a0a0);
	drawCenteredString(fontRenderer, "memory than the DS has.", width / 2, 58, 0xa0a0a0);
	drawCenteredString(fontRenderer, "The world has been closed. Anything", width / 2, 78, 0xa0a0a0);
	drawCenteredString(fontRenderer, "since its last save may be lost.", width / 2, 88, 0xa0a0a0);
	GuiScreen::drawScreen(i, j, f);
	return;
#endif
	drawCenteredString(fontRenderer, "Out of memory!",                                                  width / 2,      (height / 4 - 60) + 20,      0xffffff);
	drawString(fontRenderer,        "Minecraft has run out of memory.",                                 width / 2 - 140, (height / 4 - 60) + 60 + 0,  0xa0a0a0);
	drawString(fontRenderer,        "This could be caused by a bug in the game or by the",              width / 2 - 140, (height / 4 - 60) + 60 + 18, 0xa0a0a0);
	drawString(fontRenderer,        "Java Virtual Machine not being allocated enough",                   width / 2 - 140, (height / 4 - 60) + 60 + 27, 0xa0a0a0);
	drawString(fontRenderer,        "memory. If you are playing in a web browser, try",                  width / 2 - 140, (height / 4 - 60) + 60 + 36, 0xa0a0a0);
	drawString(fontRenderer,        "downloading the game and playing it offline.",                      width / 2 - 140, (height / 4 - 60) + 60 + 45, 0xa0a0a0);
	drawString(fontRenderer,        "To prevent level corruption, the current game has quit.",           width / 2 - 140, (height / 4 - 60) + 60 + 63, 0xa0a0a0);
	drawString(fontRenderer,        "Please restart the game.",                                          width / 2 - 140, (height / 4 - 60) + 60 + 81, 0xa0a0a0);
#ifdef WII_PLATFORM
	// This is a pre-cleanup snapshot. Minecraft::freeMemoryForCrash() has
	// already released world data by the time this screen is drawn, so querying
	// the allocator here would hide the cause rather than diagnose it.
	const int diagY = (height / 4 - 60) + 60 + 108;
	drawString(fontRenderer, platformOomDiagnosticLine(0), width / 2 - 140, diagY,      0xffff55);
	drawString(fontRenderer, platformOomDiagnosticLine(1), width / 2 - 140, diagY + 10, 0xe0e0e0);
	drawString(fontRenderer, platformOomDiagnosticLine(2), width / 2 - 140, diagY + 20, 0xe0e0e0);
	drawString(fontRenderer, platformOomDiagnosticLine(3), width / 2 - 140, diagY + 30, 0xe0e0e0);
	drawString(fontRenderer, platformOomDiagnosticLine(4), width / 2 - 140, diagY + 40, 0xe0e0e0);
#endif
	GuiScreen::drawScreen(i, j, f);
}

#pragma once

#include "Gui.h"
#include <vector>
#include <string>
#include "java/String.h"

class Minecraft;
class GuiButton;
class GuiParticle;
class FontRenderer;
class GuiTextField;

// net.minecraft.src.GuiScreen
class GuiScreen : public Gui
{
public:
	GuiScreen();
	virtual ~GuiScreen();

	virtual void drawScreen(int_t mouseX, int_t mouseY, float_t partialTick);

protected:
	virtual void keyTyped(char_t c, int_t key);

public:
	static jstring getClipboardString();
	static void setClipboardString(const std::string &text);
	static bool isCtrlKeyDown();
	static bool isShiftKeyDown();
	static bool func_50051_l() { return isCtrlKeyDown(); }
	static bool func_50049_m() { return isShiftKeyDown(); }
	static void func_50050_a(const std::string &text) { setClipboardString(text); }

protected:
	virtual void mouseClicked(int_t x, int_t y, int_t button);
	virtual void mouseMovedOrUp(int_t x, int_t y, int_t button);
	virtual void actionPerformed(GuiButton *button);
	virtual bool usesSpecializedMenuNavigation() const;

public:
	void setWorldAndResolution(Minecraft *minecraft, int_t w, int_t h);
	virtual void initGui();
	void handleInput();

protected:
	virtual void handleSpecializedMenuInput();

public:
	virtual void handleMouseInput();
	void handleKeyboardInput();
	virtual void updateScreen();
	virtual void onGuiClosed();
	// Legacy console menus normally use D-pad navigation. Containers opt in to
	// a free pointer as well, so an analogue stick can take over from a slot
	// selection without changing the behaviour of other legacy screens.
	virtual bool allowsPlatformPointerInput() const { return false; }
	// DS: the screen is shown on the bottom screen and touched there, instead
	// of being drawn over the view. What it draws is taken as it is
	// (dsi/minecraft/BottomScreenMenu.h), unless it is one that shows its
	// slots there itself (GuiContainer).
	virtual bool dsiOnBottomScreen() const;
	virtual bool dsiBottomScreenSlots() const { return false; }
	// DS: the button highlighted when the screen opens, so A never acts on a
	// button the player cannot see is chosen. A question's answer starts on
	// the safe side (GuiYesNo).
	virtual int_t dsiDefaultKeyboardSelection() const { return 0; }
	// DS: the id of the button B presses (Done, Cancel), or -1 when B does
	// nothing on this screen or the screen handles B itself.
	virtual int_t dsiBackButtonId() const { return -1; }
	virtual bool suppressesPlatformPointerInput() const { return false; }
	bool usesSpecializedMenuNavigationForPlatform() const { return usesSpecializedMenuNavigation(); }
	void drawDefaultBackground();
	void drawWorldBackground(int_t ticks);
	void drawBackground(int_t ticks);
	virtual bool doesGuiPauseGame();
	virtual void deleteWorld(bool confirmed, int_t worldNum);
	virtual void confirmClicked(bool confirmed, int_t id);
	virtual void selectNextField();
	void notifyTextFieldFocus(GuiTextField *field, bool focused);

protected:
	Minecraft *mc;

public:
	int_t width;
	int_t height;

protected:
	std::vector<GuiButton *> controlList;

public:
	bool field_948_f;

protected:
	FontRenderer *fontRenderer;

public:
	GuiParticle *guiParticles;  // field_25091_h

private:
	bool isJavaUiKeyboardNavigationEnabled() const;
	void syncKeyboardSelection();
	bool moveKeyboardSelection(int_t direction);
	bool activateKeyboardSelection();
	bool adjustKeyboardSelection(int_t direction);
	bool dsiSelectionIsSlider() const; // DS only
	bool handleJavaUiNavigationKey(int_t key);
	void moveMenuCursorToKeyboardSelection();
	void clearKeyboardSelectionFromPointer();
	void handleConsoleJavaUiNavigation();

	GuiButton *selectedButton;
	int_t keyboardSelectedControlIndex;
	GuiTextField *focusedTextField;
};

#include "LegacyControlsScreen.h"

#include <algorithm>

#include "LegacyGuiButton.h"
#include "net/minecraft/src/FontRenderer.h"
#include "net/minecraft/src/GameSettings.h"
#include "net/minecraft/src/GuiButton.h"
#include "net/minecraft/src/Minecraft.h"
#include "pc/lwjgl/Keyboard.h"
#include "platform/Input.h"
#include "platform/PlatformConfig.h"

#if PLATFORM_PS2
#include "ps2/input/Ps2PadKeyCodes.h"
#endif

#if PLATFORM_WII
#include "wii/input/WiiPadKeyCodes.h"
#endif

namespace
{
constexpr int_t BUTTON_ROW_BASE = 7000;
constexpr int_t BUTTON_PREVIOUS = 7100;
constexpr int_t BUTTON_NEXT = 7101;
constexpr int_t BUTTON_RESET = 7102;
constexpr int_t BUTTON_BACK = 7103;

bool reservedCaptureKey(int_t key)
{
#if PLATFORM_PS2
    return key == PS2_KEY_CIRCLE || key == lwjgl::Keyboard::KEY_ESCAPE;
#elif PLATFORM_WII
    return key == WII_KEY_GC_B || key == WII_KEY_WM_B || key == WII_KEY_CC_B ||
        key == lwjgl::Keyboard::KEY_ESCAPE;
#else
    return key == lwjgl::Keyboard::KEY_ESCAPE;
#endif
}

#if PLATFORM_DSI
// The DS has a fixed button layout (InputBackend_DSI.cpp), so this screen only
// lists it. "(menu)" lines are what the buttons do in a container screen.
struct DsControlLine
{
    const char *action;
    const char *buttons;
};

const DsControlLine kDsControls[] = {
    {"Move", "D-Pad"},
    {"Look", "Touch / A + D-Pad"},
    {"Jump", "B"},
    {"Attack / Break", "R"},
    {"Use / Place", "L"},
    {"Change Item", "A + L / R"},
    {"Inventory", "X"},
    {"Drop Item", "A + Y"},
    {"Sneak (on/off)", "SELECT"},
    {"Change View", "A + X"},
    {"Pause", "START"},
    {"Debug Info / Chat", "Y"},
    {"Pick Up (menu)", "A / Touch"},
    {"Place One (menu)", "L"},
    {"Quick Move (menu)", "Y"},
    {"Drop Stack (menu)", "R"},
};

constexpr int_t kDsControlCount = static_cast<int_t>(sizeof(kDsControls) / sizeof(kDsControls[0]));
#endif

const char *capturePrompt()
{
#if PLATFORM_PS2 || PLATFORM_WII
    return "Press a button...";
#else
    return "Press a key...";
#endif
}
}

LegacyControlsScreen::LegacyControlsScreen(GuiScreen *parent, GameSettings *settingsValue,
    LegacyOptionsBackgroundMode backgroundModeValue)
    : LegacyOptionsScreen(parent, settingsValue, backgroundModeValue),
      captureRow(-1), page(0), rowsPerPage(8)
{
}

void LegacyControlsScreen::initGui()
{
    captureRow = -1;
    platformSetPadRebindExclusive(false);
    rows = legacyControlsRows(settings);
    // Three of the rows are the page/reset/back navigation, so the page keeps what
    // is left of the screen. Eight stays the cap the pager was written against.
#if PLATFORM_DSI
    // No Reset row: nothing can be changed.
    constexpr int_t navRows = 2;
#else
    constexpr int_t navRows = 3;
#endif
    rowsPerPage = std::max<int_t>(3, std::min<int_t>(8,
        legacyOptionsMaxRows(width, height, LegacyOptionsLayoutPreset::Wide) - navRows));
    configureLegacyLayout(rowsPerPage + navRows, true, LegacyOptionsLayoutPreset::Wide);

    const int_t x = legacyLayout.contentX;
    const int_t w = legacyLayout.contentWidth;
    const int_t h = legacyLayout.rowHeight;

    for (int_t i = 0; i < rowsPerPage; ++i)
        controlList.push_back(new LegacyGuiButton(BUTTON_ROW_BASE + i, x, legacyLayout.rowY(i), w, h, ""));

    const int_t navY = legacyLayout.rowY(rowsPerPage);
    const int_t gap = 2;
    const int_t halfWidth = (w - gap) / 2;
    controlList.push_back(new LegacyGuiButton(BUTTON_PREVIOUS, x, navY, halfWidth, h, "Previous"));
    controlList.push_back(new LegacyGuiButton(BUTTON_NEXT, x + halfWidth + gap, navY, w - halfWidth - gap, h, "Next"));
#if PLATFORM_DSI
    controlList.push_back(new LegacyGuiButton(BUTTON_BACK, x, legacyLayout.rowY(rowsPerPage + 1), w, h, "Back"));
#else
    controlList.push_back(new LegacyGuiButton(BUTTON_RESET, x, legacyLayout.rowY(rowsPerPage + 1), w, h,
        "Reset to Defaults"));
    controlList.push_back(new LegacyGuiButton(BUTTON_BACK, x, legacyLayout.rowY(rowsPerPage + 2), w, h, "Back"));
#endif

    rebuildPage();
}

int_t LegacyControlsScreen::pageCount() const
{
#if PLATFORM_DSI
    const int_t total = kDsControlCount;
#else
    const int_t total = static_cast<int_t>(rows.size());
#endif
    if (rowsPerPage <= 0 || total == 0)
        return 1;
    return (total + rowsPerPage - 1) / rowsPerPage;
}

void LegacyControlsScreen::refreshRowLabels()
{
    for (int_t visibleRow = 0; visibleRow < rowsPerPage; ++visibleRow)
    {
        GuiButton *button = controlList[visibleRow];
        const int_t rowIndex = page * rowsPerPage + visibleRow;
#if PLATFORM_DSI
        const bool available = rowIndex >= 0 && rowIndex < kDsControlCount;
#else
        const bool available = rowIndex >= 0 && rowIndex < static_cast<int_t>(rows.size());
#endif
        button->enabled = available;
        button->enabled2 = available;
        if (!available)
        {
            button->displayString.clear();
            continue;
        }

#if PLATFORM_DSI
        std::string dsLabel = std::string(kDsControls[rowIndex].action) + ": " + kDsControls[rowIndex].buttons;
        if (fontRenderer != nullptr)
            dsLabel = fontRenderer->trimStringToWidth(dsLabel, legacyLayout.contentWidth - 8);
        button->displayString = dsLabel;
        continue;
#endif

        const LegacyControlsBindingRow &row = rows[rowIndex];
        std::string value;
        if (captureRow == rowIndex)
            value = capturePrompt();
        else
        {
            value = legacyControlsBindingLabel(settings, row);
            if (legacyControlsBindingConflicts(settings, row))
                value = std::string("\xc2\xa7" "c") + value;
        }

        std::string label = row.label + "    " + value;
        if (fontRenderer != nullptr)
            label = fontRenderer->trimStringToWidth(label, legacyLayout.contentWidth - 8);
        button->displayString = label;
    }
}

void LegacyControlsScreen::rebuildPage()
{
    const int_t count = pageCount();
    if (page < 0)
        page = 0;
    if (page >= count)
        page = count - 1;

    refreshRowLabels();
    controlList[rowsPerPage]->enabled = page > 0;
    controlList[rowsPerPage + 1]->enabled = page + 1 < count;
    syncLegacySelection();
}

void LegacyControlsScreen::beginCapture(int_t visibleRow)
{
    const int_t rowIndex = page * rowsPerPage + visibleRow;
    if (rowIndex < 0 || rowIndex >= static_cast<int_t>(rows.size()))
        return;

    captureRow = rowIndex;
    platformSetPadRebindExclusive(true);
    refreshRowLabels();
}

void LegacyControlsScreen::cancelCapture()
{
    if (captureRow < 0)
        return;
    captureRow = -1;
    platformSetPadRebindExclusive(false);
    refreshRowLabels();
}

void LegacyControlsScreen::applyCapturedKey(int_t key)
{
    if (captureRow < 0 || captureRow >= static_cast<int_t>(rows.size()))
        return;
    if (!legacyControlsApplyCapturedKey(settings, rows[captureRow], key))
        return;

    captureRow = -1;
    platformSetPadRebindExclusive(false);
    refreshRowLabels();
}

void LegacyControlsScreen::resetDefaults()
{
    cancelCapture();
    if (settings == nullptr)
        return;
    settings->resetControlBindingsToDefaults();
    rows = legacyControlsRows(settings);
    rebuildPage();
}

void LegacyControlsScreen::actionPerformed(GuiButton *button)
{
    if (button == nullptr || !button->enabled)
        return;

    if (button->id >= BUTTON_ROW_BASE && button->id < BUTTON_ROW_BASE + rowsPerPage)
    {
#if PLATFORM_DSI
        return; // A list, not bindings.
#endif
        beginCapture(button->id - BUTTON_ROW_BASE);
        return;
    }
    if (button->id == BUTTON_PREVIOUS)
    {
        --page;
        rebuildPage();
        return;
    }
    if (button->id == BUTTON_NEXT)
    {
        ++page;
        rebuildPage();
        return;
    }
    if (button->id == BUTTON_RESET)
    {
        resetDefaults();
        return;
    }
    if (button->id == BUTTON_BACK)
    {
        cancelCapture();
        returnToParent();
    }
}

void LegacyControlsScreen::keyTyped(char_t c, int_t key)
{
    if (captureRow >= 0)
    {
        if (reservedCaptureKey(key))
        {
            cancelCapture();
#if PLATFORM_PS2 || PLATFORM_WII
            // The reserved Back button is also a menu-navigation edge. Consume
            // the same latched press so it cannot immediately close Controls.
            (void)platformTextInputSnapshot(platformMenuPad());
#endif
            return;
        }
        applyCapturedKey(key);
        return;
    }
    LegacyOptionsScreen::keyTyped(c, key);
}

void LegacyControlsScreen::mouseClicked(int_t x, int_t y, int_t button)
{
#if !PLATFORM_PS2 && !PLATFORM_WII
    if (captureRow >= 0)
    {
        applyCapturedKey(-100 + button);
        return;
    }
#else
    if (captureRow >= 0)
        return;
#endif
    LegacyOptionsScreen::mouseClicked(x, y, button);
}

void LegacyControlsScreen::updateScreen()
{
    if (captureRow >= 0)
    {
        GuiScreen::updateScreen();
        syncLegacySelection();
        return;
    }
    LegacyOptionsScreen::updateScreen();
}

void LegacyControlsScreen::drawScreen(int_t mouseX, int_t mouseY, float_t partialTick)
{
    drawLegacyBackground(partialTick);
    updateLegacyPointerHover(mouseX, mouseY);
    GuiScreen::drawScreen(mouseX, mouseY, partialTick);
}

void LegacyControlsScreen::onGuiClosed()
{
    platformSetPadRebindExclusive(false);
    captureRow = -1;
}

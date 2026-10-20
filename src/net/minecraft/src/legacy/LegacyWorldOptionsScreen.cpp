#include "LegacyWorldOptionsScreen.h"

#include "LegacyGuiButton.h"
#include "LegacyMainMenuLayout.h"
#include "net/minecraft/src/FontRenderer.h"
#include "net/minecraft/src/GuiRenameWorld.h"
#include "net/minecraft/src/GuiYesNo.h"
#include "net/minecraft/src/ISaveFormat.h"
#include "net/minecraft/src/Minecraft.h"
#include "net/minecraft/src/StringTranslate.h"

namespace
{
enum LegacyWorldOptionsButtonId
{
    BUTTON_RENAME = 100,
    BUTTON_DELETE = 101,
    BUTTON_BACK = 200
};
}

LegacyWorldOptionsScreen::LegacyWorldOptionsScreen(GuiScreen *parent, const std::string &saveFileNameValue,
    const std::string &worldNameValue)
    : LegacyOptionsScreen(parent, nullptr), saveFileName(saveFileNameValue), worldName(worldNameValue)
{
}

void LegacyWorldOptionsScreen::initGui()
{
    configureLegacyLayout(3, false);
    const LegacyMainMenuLayout layout = legacyMainMenuLayout(width, height, 3);
    const int_t stride = layout.buttonHeight + layout.buttonSpacing;
    StringTranslate *tr = StringTranslate::getInstance();
    const std::string labels[] = {
        tr->translateKey("selectWorld.rename"),
        tr->translateKey("selectWorld.delete"),
        tr->translateKey("gui.cancel")
    };
    const int_t ids[] = { BUTTON_RENAME, BUTTON_DELETE, BUTTON_BACK };
    for (int_t i = 0; i < 3; ++i)
    {
        controlList.push_back(new LegacyGuiButton(ids[i], layout.buttonX,
            layout.firstButtonY + i * stride, layout.buttonWidth, layout.buttonHeight, labels[i]));
    }
}

void LegacyWorldOptionsScreen::actionPerformed(GuiButton *button)
{
    if (button == nullptr || !button->enabled)
        return;

    switch (button->id)
    {
    case BUTTON_RENAME:
        // Renaming leads back to the list, which reads the new name in again.
        mc->displayGuiScreen(new GuiRenameWorld(parentScreen, saveFileName));
        return;
    case BUTTON_DELETE:
    {
        StringTranslate *tr = StringTranslate::getInstance();
        mc->displayGuiScreen(new GuiYesNo(this, tr->translateKey("selectWorld.deleteQuestion"),
            "'" + worldName + "' " + tr->translateKey("selectWorld.deleteWarning"),
            tr->translateKey("selectWorld.deleteButton"), tr->translateKey("gui.cancel"), 0));
        return;
    }
    case BUTTON_BACK:
        returnToParent();
        return;
    default:
        return;
    }
}

void LegacyWorldOptionsScreen::confirmClicked(bool confirmed, int_t)
{
    if (!confirmed)
    {
        mc->displayGuiScreen(this);
        return;
    }
    ISaveFormat *saveFormat = mc->getSaveLoader();
    saveFormat->flushCache();
    saveFormat->deleteWorldDirectory(saveFileName);
    returnToParent();
}

void LegacyWorldOptionsScreen::drawScreen(int_t mouseX, int_t mouseY, float_t partialTick)
{
    drawLegacyBackground(partialTick);
    updateLegacyPointerHover(mouseX, mouseY);
    GuiScreen::drawScreen(mouseX, mouseY, partialTick);
    if (!controlList.empty())
        drawCenteredString(fontRenderer, worldName, width / 2, controlList[0]->yPosition - 14, 0xffffff);
}

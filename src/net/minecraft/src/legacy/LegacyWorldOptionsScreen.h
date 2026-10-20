#pragma once

#include <string>

#include "LegacyOptionsScreen.h"

// What can be done to a saved world other than playing it: rename it or delete
// it. Opened from the Play Game list (X on a DS) for the highlighted world.
class LegacyWorldOptionsScreen : public LegacyOptionsScreen
{
public:
    LegacyWorldOptionsScreen(GuiScreen *parent, const std::string &saveFileName, const std::string &worldName);
    void initGui() override;
    void drawScreen(int_t mouseX, int_t mouseY, float_t partialTick) override;
    void confirmClicked(bool confirmed, int_t id) override;

protected:
    void actionPerformed(GuiButton *button) override;

private:
    std::string saveFileName;
    std::string worldName;
};

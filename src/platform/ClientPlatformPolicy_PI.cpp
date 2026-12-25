#include "platform/ClientPlatformPolicy.h"

#include "net/minecraft/src/GameResources.h"
#include "pc/CrashHandler.h"

namespace ClientPlatformPolicy
{
int initialWidth()
{
    // Keep the Pi 1's default framebuffer workload modest; users can still
    // resize the window or change the display mode.
    return 640;
}

int initialHeight()
{
    return 480;
}

std::string minecraftDirectory()
{
    return GameResources::getExeDir() + "/.minecraft";
}

bool saveConverterUsesSavesSubdirectory()
{
    return true;
}

void applyGameSettingsDefaults(GameSettings*)
{
    // PlatformGameDefaults supplies the Pi performance profile.
}

void preloadStartupTextures(RenderEngine*) {}
void releaseWorldEntryAssets(RenderEngine*) {}
void releaseWorldExitAssets(RenderEngine*) {}

int panoramaSampleGrid()
{
    return 4;
}

void reportCrash(const std::string& description)
{
    CrashHandler::Crash(description);
}
}

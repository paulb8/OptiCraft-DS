#include "platform/GameSettingsBackend.h"

#include "platform/PlatformConfig.h"
#include "platform/PlatformTuning.h"
#include "net/minecraft/src/GameSettings.h"

void platformGameSettingsInitialize(GameSettings& settings)
{
    // Raspberry Pi uses the GLES2 backend directly; there is no desktop
    // OpenGL/Direct3D backend preference to persist.
    settings.renderBackend = 0;
}

void platformGameSettingsResetControlBindings(GameSettings&) {}
int_t platformGameSettingsDefaultChunkUpdates() { return 1; }
int_t platformGameSettingsDefaultConnectedTextures() { return 2; }

int_t platformGameSettingsCycleRenderDistance(int_t current, int_t delta)
{
    current = platformGameSettingsClampRenderDistance(current);
    if (delta > 0)
        return current == 3 ? 2 : 3;
    if (delta < 0)
        return current == 2 ? 3 : 2;
    return current;
}

int_t platformGameSettingsClampRenderDistance(int_t value)
{
    return value < 2 ? 2 : (value > 3 ? 3 : value);
}

int_t platformGameSettingsClampFineRenderDistance(int_t value)
{
    const int_t maximum = PLATFORM_VISIBLE_CHUNK_RADIUS * 16;
    return value < 32 ? 32 : (value > maximum ? maximum : value);
}

void platformGameSettingsUpdateRenderDistanceFromFine(int_t fineDistance, int_t& renderDistance)
{
    fineDistance = platformGameSettingsClampFineRenderDistance(fineDistance);
    renderDistance = 3;
    if (fineDistance > 32) renderDistance = 2;
    if (fineDistance > 64) renderDistance = 1;
    if (fineDistance > 128) renderDistance = 0;
}

bool platformGameSettingsAnaglyphValue(bool, bool requested) { return requested; }

bool platformGameSettingsLoadOption(GameSettings&, const std::string& key, const std::string&)
{
    // "renderBackend" belongs to the desktop PC backend and is ignored here.
    return key == "renderBackend";
}

void platformGameSettingsFinalizeLoad(GameSettings&) {}
void platformGameSettingsSyncControllerBindings(const GameSettings&) {}

void platformGameSettingsAddKnownKeys(std::unordered_set<std::string>&) {}

void platformGameSettingsWriteOptions(const GameSettings&, std::ostream&) {}

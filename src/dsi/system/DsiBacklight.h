#pragma once

// The screens' backlight, for the pause menu's Brightness button: a DS Lite
// has no way to change it once a game is running. Levels are 1 (dimmest) to
// 4; 0 leaves the console as it was switched on.
void dsiSetBacklight(int level);

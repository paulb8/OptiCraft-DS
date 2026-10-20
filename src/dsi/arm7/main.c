// SPDX-License-Identifier: Zlib
// SPDX-FileNotice: Modified from the BlocksDS default ARM7 core (v1.24.0,
// sys/arm7/main_core/source/main.c).
//
// Copyright (C) 2005 Michael Noland (joat)
// Copyright (C) 2005 Jason Rogers (Dovoto)
// Copyright (C) 2005-2015 Dave Murphy (WinterMute)
// Copyright (C) 2023 Antonio Niño Díaz

// The game's ARM7 program. The same as BlocksDS's default core but for how it
// ends:
//
// - A DSi's power button, pressed briefly, means "back to the system menu".
//   The default core leaves at once, which resets the console under the
//   game: nothing is saved. This one tells the game (FIFO_USER_01, value 1)
//   and leaves when the game says it has saved (value 2), or after
//   EXIT_WAIT_FRAMES if it never does, or at a second press.
// - The default core also leaves when SELECT, START, L and R are held
//   together, the soft reset of many DS games. That is kept, on any console,
//   but goes the same way as the power button: the game saves first.

#include <nds.h>

#if defined(USE_DSWIFI)
#include <dswifi7.h>
#endif

#define FIFO_GAME_EXIT    FIFO_USER_01
#define EXIT_ASKED        1  // to the ARM9: the power button was pressed
#define EXIT_READY        2  // from the ARM9: saved, go ahead
#define EXIT_WAIT_FRAMES  (60 * 45)

static volatile bool exit_loop = false;
static volatile int exit_wait = 0;

static void power_button_callback(void)
{
    if (exit_wait > 0)
    {
        exit_loop = true; // pressed again: now
        return;
    }
    exit_wait = EXIT_WAIT_FRAMES;
    fifoSendValue32(FIFO_GAME_EXIT, EXIT_ASKED);
}

static void game_exit_handler(u32 value, void *userdata)
{
    (void)userdata;
    if (value == EXIT_READY)
        exit_loop = true;
}

#if defined(USE_DSWIFI)
// The DS's own Wi-Fi chip has a "post-beacon" counter that runs down from
// FFFFh a millisecond at a time and, at zero, puts the radio to sleep
// (W_POWER_TX bit 1 clear, as DSWiFi leaves it). What reloads it is the beacon
// timer, which DSWiFi only sets up when it hosts a game: as a client it relies
// on whatever the program before it left in W_BEACONINT. Where that is zero
// (an emulator started straight into the ROM, and possibly a console whose
// loader left the chip in an odd state) the counter is never reloaded and the
// link goes deaf 65.5 seconds after the radio came up, still "associated".
// Topping the counter up here keeps the radio awake either way; where the
// beacon timer does run, the counter never gets low enough for this to act.
#define NTR_W_POST_BEACON (*(vu16 *)0x04808134)

static void wifi_keep_awake(void)
{
    if (isDSiMode() || !(REG_POWERCNT & POWER_WIFI))
        return;
    const u16 left = NTR_W_POST_BEACON;
    if (left != 0 && left < 0x8000)
        NTR_W_POST_BEACON = 0xFFFF;
}
#endif

static void vblank_handler(void)
{
    inputGetAndSend();
#if defined(USE_DSWIFI)
    Wifi_Update();
    wifi_keep_awake();
#endif
}

int main(void)
{
    // Initialize sound hardware
    // Required for some functions within libnds
    enableSound();

    // Read user information from the firmware (name, birthday, etc)
    readUserSettings();

    // Stop LED blinking
    ledBlink(0);

    // Using the calibration values read from the firmware with
    // readUserSettings(), calculate some internal values to convert raw
    // coordinates into screen coordinates.
    touchInit();

    irqInit();
    fifoInit();

#if defined(USE_DSWIFI)
    installWifiFIFO();
#endif

    // Required for some functions within libnds
    installSoundFIFO();

    installSystemFIFO(); // Sleep mode, storage, firmware...
    if (isDSiMode())
        installCameraFIFO();

    fifoSetValue32Handler(FIFO_GAME_EXIT, game_exit_handler, 0);

    // Called when the power button of a DSi is pressed. No effect on a DS.
    setPowerButtonCB(power_button_callback);

    // Read current date from the RTC and setup an interrupt to update the time
    // regularly. The interrupt simply adds one second every time, it doesn't
    // read the date. Reading the RTC is very slow, so it's a bad idea to do it
    // frequently.
    initClockIRQTimer(LIBNDS_DEFAULT_TIMER_RTC);

    // Now that the FIFO is setup we can start sending input data to the ARM9.
    irqSet(IRQ_VBLANK, vblank_handler);
    irqEnable(IRQ_VBLANK);

    while (!exit_loop)
    {
        const uint16_t key_mask = KEY_SELECT | KEY_START | KEY_L | KEY_R;
        const uint16_t keys_pressed = ~REG_KEYINPUT;

        if (exit_wait > 0)
        {
            if (--exit_wait == 0)
                exit_loop = true; // the game never answered
        }
        else if ((keys_pressed & key_mask) == key_mask)
        {
            const int saved = enterCriticalSection();
            power_button_callback();
            leaveCriticalSection(saved);
        }

        swiWaitForVBlank();
    }

    // Leaving main() is what takes the console back to its menu (or to the
    // loader that started the game).
    return 0;
}

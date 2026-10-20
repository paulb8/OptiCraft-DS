#pragma once
#ifdef DSI_PLATFORM

// Music on the DS, streamed from data/music.pak (tools/ds/mksounds.py).
//
// A track is minutes long, so it is never in memory whole: its ADPCM blocks
// are read from the card two seconds ahead, and a timer interrupt decodes them
// into a quarter-second ring of samples that one sound channel plays round and
// round. The interrupt is what keeps it playing through a slow frame; reading
// the card is left to the game's own tick, which is what runs dry (to silence)
// when the game stops for longer than those two seconds.

// False if there is no music.pak or it cannot be read.
bool dsiMusicOpen();
void dsiMusicClose();
int dsiMusicTrackCount();
// Background music is the tracks without a name; the jukebox's records are
// named after the disc ("13", "cat"...). -1 when there is no such track.
int dsiMusicBackgroundCount();
int dsiMusicBackgroundTrack(int n);
int dsiMusicFindRecord(const char *name);
// Starts a track (stopping the one playing). volume is 0..127.
bool dsiMusicPlay(int track, int volume);
void dsiMusicStop();
// After the console has slept: the channel and the clock that follows it are
// started afresh, in step with each other again.
void dsiMusicResync();
bool dsiMusicPlaying();
// Once a tick: reads ahead, follows the volume, notices the end of the track.
// A record carries on unheard at volume 0 (its jukebox is out of earshot);
// music stops.
void dsiMusicUpdate(int volume, bool stopWhenSilent = true);
// Once a frame, whatever the game is doing: keeps the card read-ahead topped
// up while no world ticks (pause menu, other screens).
void dsiMusicService();

#endif

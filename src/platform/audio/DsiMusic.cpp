#ifdef DSI_PLATFORM

#include "platform/audio/DsiMusic.h"

#include "platform/Log.h"
#include "platform/Resources.h"

#include <nds.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace
{
constexpr int kMaxTracks = 32;
constexpr unsigned kBlockBytes = 1024;                     // as mksounds.py packs them
constexpr unsigned kBlocksAhead = 32;                      // two seconds at 16 kHz
constexpr unsigned kRingSamples = 4096;                    // a quarter of a second
constexpr unsigned kGuardSamples = 384;                    // never written this close behind the play position
// Signed on purpose: libnds' TIMER_FREQ macros negate the clock, and with an
// unsigned rate that wraps round to a timer of 0.58 s instead of 20 ms, longer
// than the ring.
constexpr int kInterruptsPerSecond = 50;
constexpr int kTimer = 0;

struct Track
{
	std::uint32_t offset, bytes;
	std::uint16_t rate, blockBytes;
	char name[12]; // a jukebox record's name ("13", "cat"...); empty for music
};

const std::int16_t kStepTable[89] = {
	7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107,
	118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963,
	1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
	6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794,
	32767};
const std::int8_t kIndexTable[8] = {-1, -1, -1, -1, 2, 4, 6, 8};

Track g_tracks[kMaxTracks];
int g_trackCount = 0;
FILE *g_pak = nullptr;

// Blocks read from the card and not yet decoded. Written by the game (head),
// read by the interrupt (tail); a block is there whole or not at all.
std::uint8_t g_blocks[kBlocksAhead * kBlockBytes];
volatile unsigned g_blockHead = 0, g_blockTail = 0;

alignas(4) std::int16_t g_ring[kRingSamples];

bool g_playing = false;
// One channel a speaker: a single channel in the middle reaches each speaker
// at half strength, and the music is quiet to begin with.
int g_channel = -1, g_channelRight = -1;
int g_volume = -1;
int g_rate = 16000;
std::uint32_t g_fileNext = 0, g_fileEnd = 0; // what is left of the track on the card
volatile bool g_fileDone = false;
volatile bool g_finished = false; // every sample has been played

// The interrupt's own state.
std::uint64_t g_startTicks = 0;
std::uint32_t g_period = 1047;  // sound timer units a sample: soundPeriod() of the track's rate
std::uint64_t g_written = 0;    // samples put into the ring since the start
std::uint64_t g_endAt = 0;      // g_written when the last real sample went in
int g_predictor = 0, g_stepIndex = 0;
unsigned g_blockPos = kBlockBytes; // in the block being decoded; kBlockBytes: none
bool g_highNibble = false;
bool g_drained = false;

// The period the ARM7 gives a channel played at this rate. It has to be the
// very same number: fill() works the play position out from the clock, and a
// period one unit out (1048 for 1047 at 16 kHz) moves that position fifteen
// samples a second away from the one being heard, until the ring is written
// where it is being played.
inline std::uint32_t soundPeriod(int rate)
{
	return static_cast<std::uint32_t>(-TIMER_FREQ_SHIFT(rate, 1, 1));
}

inline unsigned blocksHeld()
{
	return g_blockHead - g_blockTail;
}

// One more sample, or false when no block is to hand.
bool decodeSample(std::int16_t &out)
{
	const std::uint8_t *block = g_blocks + (g_blockTail % kBlocksAhead) * kBlockBytes;
	if (g_blockPos >= kBlockBytes)
	{
		if (blocksHeld() == 0)
			return false;
		g_predictor = static_cast<std::int16_t>(block[0] | (block[1] << 8));
		g_stepIndex = block[2] > 88 ? 88 : block[2];
		g_blockPos = 4;
		g_highNibble = false;
		out = static_cast<std::int16_t>(g_predictor);
		return true;
	}
	const int code = g_highNibble ? block[g_blockPos] >> 4 : block[g_blockPos] & 15;
	const int step = kStepTable[g_stepIndex];
	int delta = step >> 3;
	if (code & 4)
		delta += step;
	if (code & 2)
		delta += step >> 1;
	if (code & 1)
		delta += step >> 2;
	g_predictor += (code & 8) ? -delta : delta;
	if (g_predictor > 32767)
		g_predictor = 32767;
	else if (g_predictor < -32768)
		g_predictor = -32768;
	g_stepIndex += kIndexTable[code & 7];
	if (g_stepIndex < 0)
		g_stepIndex = 0;
	else if (g_stepIndex > 88)
		g_stepIndex = 88;
	out = static_cast<std::int16_t>(g_predictor);
	if (g_highNibble)
	{
		++g_blockPos;
		if (g_blockPos >= kBlockBytes)
			g_blockTail = g_blockTail + 1; // this block is done with
	}
	g_highNibble = !g_highNibble;
	return true;
}

// Fills the ring ahead of the play position. Runs in the timer interrupt, and
// once from dsiMusicPlay() before the timer is started.
void fill()
{
	// A tick of the system counter is 64 bus cycles and a sample lasts
	// 2 * g_period of them.
	const std::uint64_t played = (systemCounterGetTicks() - g_startTicks) * 32u / g_period;
	if (g_written < played + 64)
		g_written = played + 64; // fell behind (a long stall): pick up from here
	const std::uint64_t limit = played + kRingSamples - kGuardSamples;
	const std::uint64_t first = g_written;
	while (g_written < limit)
	{
		std::int16_t sample = 0;
		if (!g_drained && decodeSample(sample))
			g_endAt = g_written + 1;
		else if (g_fileDone && blocksHeld() == 0)
			g_drained = true; // silence from here on
		g_ring[g_written % kRingSamples] = sample;
		++g_written;
	}
	if (g_written != first)
	{
		// The sound hardware reads memory itself, not through the cache.
		if (g_written - first >= kRingSamples || (first % kRingSamples) > ((g_written - 1) % kRingSamples))
			DC_FlushRange(g_ring, sizeof(g_ring));
		else
			DC_FlushRange(g_ring + first % kRingSamples, static_cast<u32>(g_written - first) * 2);
	}
	if (g_drained && played > g_endAt + 64)
		g_finished = true;
}

// Reads blocks from the card while there is room for them.
void readAhead(unsigned most)
{
	while (most-- > 0 && !g_fileDone && blocksHeld() < kBlocksAhead)
	{
		if (g_fileNext + kBlockBytes > g_fileEnd)
		{
			g_fileDone = true;
			break;
		}
		std::uint8_t *block = g_blocks + (g_blockHead % kBlocksAhead) * kBlockBytes;
		if (std::fseek(g_pak, static_cast<long>(g_fileNext), SEEK_SET) != 0 ||
			std::fread(block, 1, kBlockBytes, g_pak) != kBlockBytes)
		{
			g_fileDone = true;
			break;
		}
		g_fileNext += kBlockBytes;
		g_blockHead = g_blockHead + 1;
	}
}

// Starts the ring playing from its beginning, the clock with it.
void startChannels()
{
	g_startTicks = systemCounterGetTicks();
	fill();
	g_channel = soundPlaySample(g_ring, SoundFormat_16Bit, sizeof(g_ring), g_rate, static_cast<u8>(g_volume), 0, true, 0);
	g_channelRight = soundPlaySample(g_ring, SoundFormat_16Bit, sizeof(g_ring), g_rate, static_cast<u8>(g_volume), 127,
		true, 0);
	// The channel starts about now, a little after the ring was filled
	// against the clock: the guard behind the play position covers that.
	g_startTicks = systemCounterGetTicks();
	g_playing = true;
	timerStart(kTimer, ClockDivider_1024, TIMER_FREQ_1024(kInterruptsPerSecond), fill);
}
}

bool dsiMusicOpen()
{
	dsiMusicClose();
	const std::string path = PlatformResources::baseDir() + "/data/music.pak";
	g_pak = std::fopen(path.c_str(), "rb");
	if (g_pak == nullptr)
	{
		MC_LOG_INFO("dsi", "music: no %s\n", path.c_str());
		return false;
	}
	std::setvbuf(g_pak, nullptr, _IONBF, 0);
	std::uint8_t head[8];
	// Version 1 has music only; version 2 adds a name to each entry, which
	// the records carry.
	if (std::fread(head, 1, sizeof(head), g_pak) != sizeof(head) || std::memcmp(head, "DSMU", 4) != 0 ||
		(head[4] != 1 && head[4] != 2))
	{
		dsiMusicClose();
		return false;
	}
	const bool named = head[4] == 2;
	const int listed = head[6] | (head[7] << 8);
	const int count = listed > kMaxTracks ? kMaxTracks : listed;
	int records = 0;
	for (int i = 0; i < count; ++i)
	{
		std::uint8_t entry[24];
		const std::size_t size = named ? 24 : 12;
		if (std::fread(entry, 1, size, g_pak) != size)
		{
			dsiMusicClose();
			return false;
		}
		Track &track = g_tracks[i];
		std::memcpy(&track.offset, entry, 4);
		std::memcpy(&track.bytes, entry + 4, 4);
		std::memcpy(&track.rate, entry + 8, 2);
		std::memcpy(&track.blockBytes, entry + 10, 2);
		std::memset(track.name, 0, sizeof(track.name));
		if (named)
			std::memcpy(track.name, entry + 12, sizeof(track.name) - 1);
		if (track.name[0] != 0)
			++records;
	}
	g_trackCount = count;
	MC_LOG_INFO("dsi", "music: %d tracks, %d of them records\n", count, records);
	return true;
}

void dsiMusicClose()
{
	dsiMusicStop();
	if (g_pak != nullptr)
		std::fclose(g_pak);
	g_pak = nullptr;
	g_trackCount = 0;
}

int dsiMusicTrackCount()
{
	return g_trackCount;
}

int dsiMusicBackgroundCount()
{
	int count = 0;
	for (int i = 0; i < g_trackCount; ++i)
		count += g_tracks[i].name[0] == 0 ? 1 : 0;
	return count;
}

int dsiMusicBackgroundTrack(int n)
{
	for (int i = 0; i < g_trackCount; ++i)
	{
		if (g_tracks[i].name[0] == 0 && n-- == 0)
			return i;
	}
	return -1;
}

int dsiMusicFindRecord(const char *name)
{
	if (name == nullptr || name[0] == 0)
		return -1;
	for (int i = 0; i < g_trackCount; ++i)
	{
		if (std::strncmp(g_tracks[i].name, name, sizeof(g_tracks[i].name)) == 0)
			return i;
	}
	return -1;
}

void dsiMusicStop()
{
	if (!g_playing)
		return;
	timerStop(kTimer);
	if (g_channel >= 0)
		soundKill(g_channel);
	if (g_channelRight >= 0)
		soundKill(g_channelRight);
	g_channel = g_channelRight = -1;
	g_playing = false;
}

bool dsiMusicPlaying()
{
	return g_playing;
}

bool dsiMusicPlay(int track, int volume)
{
	dsiMusicStop();
	if (g_pak == nullptr || track < 0 || track >= g_trackCount || volume <= 0)
		return false;
	const Track &chosen = g_tracks[track];
	if (chosen.blockBytes != kBlockBytes || chosen.rate == 0 || chosen.bytes < kBlockBytes)
		return false;

	g_fileNext = chosen.offset;
	g_fileEnd = chosen.offset + chosen.bytes;
	g_fileDone = false;
	g_finished = false;
	g_drained = false;
	g_blockHead = g_blockTail = 0;
	g_blockPos = kBlockBytes;
	g_written = 0;
	g_endAt = 0;
	g_period = soundPeriod(chosen.rate);
	std::memset(g_ring, 0, sizeof(g_ring));
	readAhead(8);

	g_volume = volume > 127 ? 127 : volume;
	g_rate = chosen.rate;
	startChannels();
	MC_LOG_INFO("dsi", "music: track %d, %u KB\n", track, (unsigned)(chosen.bytes / 1024));
	return true;
}

void dsiMusicResync()
{
	if (!g_playing)
		return;
	timerStop(kTimer);
	if (g_channel >= 0)
		soundKill(g_channel);
	if (g_channelRight >= 0)
		soundKill(g_channelRight);
	g_channel = g_channelRight = -1;
	if (g_drained)
	{
		// Only the tail in the ring was left to play.
		g_playing = false;
		return;
	}
	// The decoder carries on from where it was; what the ring still held
	// (a quarter of a second at most) is skipped.
	g_written = 0;
	g_endAt = 0;
	std::memset(g_ring, 0, sizeof(g_ring));
	startChannels();
}

void dsiMusicUpdate(int volume, bool stopWhenSilent)
{
	if (!g_playing)
		return;
	if ((volume <= 0 && stopWhenSilent) || g_finished)
	{
		dsiMusicStop();
		return;
	}
	if (volume < 0)
		volume = 0;
	if (volume > 127)
		volume = 127;
	if (volume != g_volume && g_channel >= 0)
	{
		g_volume = volume;
		soundSetVolume(g_channel, static_cast<u8>(volume));
		if (g_channelRight >= 0)
			soundSetVolume(g_channelRight, static_cast<u8>(volume));
	}
	readAhead(4);
}

void dsiMusicService()
{
	// dsiMusicUpdate() is called from the world tick only, and the two
	// seconds read ahead ran dry two seconds into a pause.
	if (g_playing && !g_finished)
		readAhead(2);
}

#endif // DSI_PLATFORM

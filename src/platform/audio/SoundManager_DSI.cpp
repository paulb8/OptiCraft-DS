#include "net/minecraft/src/SoundManager.h"
#include "platform/Log.h"

#ifdef DSI_PLATFORM

#include "java/System.h"
#include "net/minecraft/src/EntityLiving.h"
#include "net/minecraft/src/GameSettings.h"
#include "platform/Resources.h"
#include "platform/audio/AudioSpatialization.h"
#include "platform/audio/DsiMusic.h"
#include "platform/PlatformTuning.h"

#include <nds.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

// Sound effects on the DS. The console mixes sixteen channels in hardware and
// decodes IMA ADPCM itself, so a sound costs the game nothing while it plays:
// all there is to do is have its samples in memory and tell the sound
// hardware where. The samples come from data/sounds.pak (tools/ds/mksounds.py
// packs it from the game's .ogg files), read when a sound is first wanted
// into a fixed cache that the least recently placed sounds are pushed out of.
// Nothing here touches the heap.
//
// Music is streamed from a pack of its own (DsiMusic.h). Records are not
// played.

void *SoundManager::sndSystem = nullptr;
bool  SoundManager::loaded    = false;

namespace
{
constexpr int kMaxNames = 192;
constexpr int kMaxVariants = 448;
constexpr int kMaxCached = 32;
constexpr int kStaticPoolBytes = PLATFORM_DSI_SOUND_CACHE_BYTES;

struct PakName
{
	std::uint32_t hash;
	std::uint16_t first, count;
};
struct PakVariant
{
	std::uint32_t offset, bytes;
	std::uint16_t rate, pad;
};
struct Cached
{
	std::int16_t variant; // -1: free
	std::uint32_t offset, bytes; // in the pool
	long_t busyUntilMs;          // still playing until then
	long_t startedMs;
};

PakName g_names[kMaxNames];
PakVariant g_variants[kMaxVariants];
int g_nameCount = 0, g_variantCount = 0;
FILE *g_pak = nullptr;
alignas(4) std::uint8_t g_staticPool[kStaticPoolBytes];
// With big RAM (a DSi in DSi mode) a larger cache is taken from the heap.
std::uint8_t *g_pool = g_staticPool;
int kPoolBytes = kStaticPoolBytes;
Cached g_cached[kMaxCached];
std::uint32_t g_cursor = 0;
int g_loadsThisTick = 0;
long_t g_loadTickMs = 0;
AudioListenerState g_listener;
float g_listenerYaw = 0.0f;
std::uint32_t g_pick = 12345;
int g_forcedTrack = -1;
// A record playing in a jukebox (it has the music channel), and where.
bool g_recordPlaying = false;
float g_recordX = 0.0f, g_recordY = 0.0f, g_recordZ = 0.0f;

// As loud as vanilla's record (half the effects volume) at the jukebox, fading
// out over 64 blocks.
int recordVolume(const GameSettings *options)
{
	const float attenuation = audioStreamingAttenuation(g_listener, g_recordX, g_recordY, g_recordZ);
	return static_cast<int>(0.5f * attenuation * options->soundVolume * 127.0f + 0.5f);
}

std::uint32_t hashName(const std::string &name)
{
	std::uint32_t h = 0x811c9dc5u;
	for (char c : name)
	{
		if (c >= 'A' && c <= 'Z')
			c = static_cast<char>(c + 32);
		h = (h ^ static_cast<std::uint8_t>(c)) * 0x01000193u;
	}
	return h;
}

const PakName *findName(const std::string &name)
{
	const std::uint32_t hash = hashName(name);
	int low = 0, high = g_nameCount - 1;
	while (low <= high)
	{
		const int mid = (low + high) / 2;
		if (g_names[mid].hash == hash)
			return &g_names[mid];
		if (g_names[mid].hash < hash)
			low = mid + 1;
		else
			high = mid - 1;
	}
	return nullptr;
}

void closePak()
{
	if (g_pak != nullptr)
		std::fclose(g_pak);
	g_pak = nullptr;
	g_nameCount = g_variantCount = 0;
}

bool openPak()
{
	closePak();
	const std::string path = PlatformResources::baseDir() + "/data/sounds.pak";
	g_pak = std::fopen(path.c_str(), "rb");
	if (g_pak == nullptr)
	{
		MC_LOG_INFO("dsi", "sound: no %s, the game stays silent\n", path.c_str());
		return false;
	}
	// Whole samples are read straight into the cache: a buffer in between
	// would only be memory and a second copy.
	std::setvbuf(g_pak, nullptr, _IONBF, 0);
	std::uint8_t head[12];
	if (std::fread(head, 1, sizeof(head), g_pak) != sizeof(head) || std::memcmp(head, "DSND", 4) != 0 ||
		head[4] != 1 || head[5] != 0)
	{
		MC_LOG_ERROR("dsi", "sound: %s is not a sound pack this build reads\n", path.c_str());
		closePak();
		return false;
	}
	const int names = head[6] | (head[7] << 8);
	const int variants = head[8] | (head[9] << 8);
	if (names > kMaxNames || variants > kMaxVariants ||
		std::fread(g_names, sizeof(PakName), names, g_pak) != static_cast<std::size_t>(names) ||
		std::fread(g_variants, sizeof(PakVariant), variants, g_pak) != static_cast<std::size_t>(variants))
	{
		MC_LOG_ERROR("dsi", "sound: %s has an index this build cannot hold\n", path.c_str());
		closePak();
		return false;
	}
	g_nameCount = names;
	g_variantCount = variants;
	MC_LOG_INFO("dsi", "sound: %d sounds in %d samples, %d KB cache\n", names, variants, kPoolBytes / 1024);
	return true;
}

// The cached copy of a sample, read from the card if need be; nullptr when it
// cannot be had right now.
Cached *fetch(int variant, long_t nowMs)
{
	for (Cached &entry : g_cached)
		if (entry.variant == variant)
			return &entry;

	const PakVariant &source = g_variants[variant];
	if (source.bytes < 8 || source.bytes > static_cast<std::uint32_t>(kPoolBytes))
		return nullptr;
	// Reading is a stall of its own on a real card: a few a tick at most.
	if (nowMs - g_loadTickMs >= 50)
	{
		g_loadTickMs = nowMs;
		g_loadsThisTick = 0;
	}
	if (g_loadsThisTick >= PLATFORM_DSI_SOUND_LOADS_PER_TICK)
		return nullptr;

	// Samples are laid down one after another, round and round; what a new
	// one lands on is forgotten, unless it is still sounding.
	std::uint32_t at = g_cursor;
	if (at + source.bytes > static_cast<std::uint32_t>(kPoolBytes))
		at = 0;
	Cached *slot = nullptr;
	for (Cached &entry : g_cached)
	{
		if (entry.variant < 0)
		{
			if (slot == nullptr)
				slot = &entry;
			continue;
		}
		if (entry.offset < at + source.bytes && at < entry.offset + entry.bytes)
		{
			if (entry.busyUntilMs > nowMs)
				return nullptr;
			entry.variant = -1;
			if (slot == nullptr)
				slot = &entry;
		}
	}
	if (slot == nullptr)
	{
		// Every slot holds a sample elsewhere in the pool: give up the oldest
		// one that has fallen silent.
		for (Cached &entry : g_cached)
			if (entry.busyUntilMs <= nowMs && (slot == nullptr || entry.startedMs < slot->startedMs))
				slot = &entry;
		if (slot == nullptr)
			return nullptr;
	}

	++g_loadsThisTick;
	if (std::fseek(g_pak, static_cast<long>(source.offset), SEEK_SET) != 0 ||
		std::fread(g_pool + at, 1, source.bytes, g_pak) != source.bytes)
	{
		slot->variant = -1;
		return nullptr;
	}
	// The sound hardware reads memory itself, not through this CPU's cache.
	DC_FlushRange(g_pool + at, source.bytes);
	slot->variant = static_cast<std::int16_t>(variant);
	slot->offset = at;
	slot->bytes = source.bytes;
	slot->busyUntilMs = 0;
	slot->startedMs = 0;
	g_cursor = at + source.bytes;
	return slot;
}

// volume 0..1, pan -1 (left) .. 1 (right)
void play(const std::string &name, float volume, float pan, float pitch)
{
	if (g_pak == nullptr || volume <= 0.0f)
		return;
	const PakName *sound = findName(name);
	if (sound == nullptr || sound->count == 0)
	{
		// Said once for each name, so that a log shows what the pack lacks.
		static std::uint32_t s_missing[16];
		static int s_missingCount = 0;
		const std::uint32_t hash = hashName(name);
		bool known = false;
		for (int i = 0; i < s_missingCount; ++i)
			known = known || s_missing[i] == hash;
		if (!known && s_missingCount < 16)
		{
			s_missing[s_missingCount++] = hash;
			MC_LOG_INFO("dsi", "sound: no '%s' in the pack\n", name.c_str());
		}
		return;
	}
	g_pick = g_pick * 1664525u + 1013904223u;
	const int variant = sound->first + static_cast<int>((g_pick >> 16) % sound->count);
	if (variant >= g_variantCount)
		return;

	const long_t nowMs = System::currentTimeMillis();
	Cached *sample = fetch(variant, nowMs);
	if (sample == nullptr)
		return;
	// The same sample twice within a moment (a herd stepping in time) is one
	// sound, only louder.
	if (sample->startedMs != 0 && nowMs - sample->startedMs < 40)
		return;

	if (pitch < 0.5f)
		pitch = 0.5f;
	if (pitch > 2.0f)
		pitch = 2.0f;
	const int frequency = static_cast<int>(static_cast<float>(g_variants[variant].rate) * pitch);
	int level = static_cast<int>(volume * PLATFORM_DSI_SOUND_GAIN * 127.0f);
	if (level > 127)
		level = 127;
	if (level <= 0)
		return;
	int position = 64 + static_cast<int>(pan * 56.0f);
	position = position < 0 ? 0 : position > 127 ? 127 : position;

	soundPlaySample(g_pool + sample->offset, SoundFormat_ADPCM, sample->bytes, static_cast<u16>(frequency),
		static_cast<u8>(level), static_cast<u8>(position), false, 0);
	const long_t samples = static_cast<long_t>(sample->bytes - 4) * 2;
	const long_t until = nowMs + samples * 1000 / frequency + 60;
	if (until > sample->busyUntilMs)
		sample->busyUntilMs = until;
	sample->startedMs = nowMs;
}
}

SoundManager::SoundManager()
    : soundPoolSounds(), soundPoolStreaming(), soundPoolMusic(), soundVolume(0),
      options(nullptr), rand(), ticksBeforeMusic(0)
{
}

void SoundManager::loadSoundSettings(GameSettings *gamesettings)
{
	options = gamesettings;
	if (dsiBigRam() && g_pool == g_staticPool)
	{
		if (void *big = std::malloc(PLATFORM_DSI_SOUND_CACHE_BYTES_BIG))
		{
			g_pool = static_cast<std::uint8_t *>(big);
			kPoolBytes = PLATFORM_DSI_SOUND_CACHE_BYTES_BIG;
		}
	}
	for (Cached &entry : g_cached)
		entry.variant = -1;
	g_cursor = 0;
	loaded = openPak();
	// Music has a pack of its own and plays without the effects' one.
	const bool music = dsiMusicOpen();
	if (loaded || music)
		soundEnable();
	ticksBeforeMusic = rand.nextInt(1200) + 400;
	// Test hook: data/musicnow.txt holding a track number starts that track
	// as soon as a world is entered.
	if (FILE *now = std::fopen((PlatformResources::baseDir() + "/data/musicnow.txt").c_str(), "rb"))
	{
		int track = 0;
		if (std::fscanf(now, "%d", &track) == 1)
		{
			ticksBeforeMusic = 0;
			g_forcedTrack = track;
		}
		std::fclose(now);
	}
}

void SoundManager::onSoundOptionsChanged() {}

void SoundManager::closeMinecraft()
{
	loaded = false;
	closePak();
	dsiMusicClose();
}

// The pack is the list of sounds; the resource folders are not scanned.
void SoundManager::addSound(const jstring &, const std::string &) {}
void SoundManager::addStreaming(const jstring &, const std::string &) {}
void SoundManager::addMusic(const jstring &, const std::string &) {}
// Once a tick while in a world. As in the game: a track, then ten to twenty
// minutes without one.
void SoundManager::playRandomMusicIfReady()
{
	if (options == nullptr || dsiMusicTrackCount() == 0)
		return;
	if (g_recordPlaying)
	{
		// Played to the end, the music waits its usual while to come back.
		g_recordPlaying = dsiMusicPlaying();
		dsiMusicUpdate(recordVolume(options), false);
		return;
	}
	const int volume = static_cast<int>(options->musicVolume * 127.0f);
	if (dsiMusicPlaying())
	{
		dsiMusicUpdate(volume);
		return;
	}
	if (volume <= 0)
		return;
	if (ticksBeforeMusic > 0)
	{
		--ticksBeforeMusic;
		return;
	}
	const int background = dsiMusicBackgroundCount();
	if (background == 0)
		return;
	dsiMusicPlay(dsiMusicBackgroundTrack(g_forcedTrack >= 0 ? g_forcedTrack % background : rand.nextInt(background)), volume);
	g_forcedTrack = -1;
	ticksBeforeMusic = rand.nextInt(12000) + 12000;
}

bool SoundManager::playMusicFileNow(const std::string &) { return false; }

void SoundManager::dsiAfterSleep()
{
	dsiMusicResync();
}

void SoundManager::setListenerPosition(EntityLiving *entity, float partialTick)
{
	if (entity == nullptr)
		return;
	updateAudioListener(g_listener, entity, partialTick);
	g_listenerYaw = entity->rotationYaw;
}

// A jukebox: s is the disc ("13", "cat"...), empty when one is taken out.
// The record takes the music channel, so background music stops, as it does
// in the game.
void SoundManager::playStreaming(const jstring &s, float x, float y, float z, float volume, float)
{
	if (s.empty())
	{
		if (g_recordPlaying)
		{
			dsiMusicStop();
			MC_LOG_INFO("dsi", "music: record taken out\n");
		}
		g_recordPlaying = false;
		return;
	}
	if (options == nullptr || volume <= 0.0f)
		return;
	const int track = dsiMusicFindRecord(s.c_str());
	if (track < 0)
	{
		MC_LOG_INFO("dsi", "music: no record '%s' in music.pak\n", s.c_str());
		return;
	}
	g_recordX = x + 0.5f;
	g_recordY = y + 0.5f;
	g_recordZ = z + 0.5f;
	if (dsiMusicPlay(track, recordVolume(options)))
	{
		g_recordPlaying = true;
		MC_LOG_INFO("dsi", "music: record '%s'\n", s.c_str());
		ticksBeforeMusic = rand.nextInt(12000) + 12000;
	}
}

void SoundManager::playSound(const jstring &s, float x, float y, float z, float volume, float pitch)
{
	if (!loaded || options == nullptr || options->soundVolume == 0.0f || volume <= 0.0f)
		return;
	const float attenuation = audioSpatialAttenuation(g_listener, x, y, z, volume);
	if (attenuation <= 0.0f)
		return;

	// Left or right of where the player faces. Yaw 0 looks along +z, and the
	// player's right-hand side is then -x.
	const float dx = x - g_listener.x;
	const float dz = z - g_listener.z;
	const float flat = std::sqrt(dx * dx + dz * dz);
	float pan = 0.0f;
	if (flat > 1.0f)
	{
		const float yaw = g_listenerYaw * 0.017453292f;
		pan = (-std::cos(yaw) * dx - std::sin(yaw) * dz) / flat;
	}
	play(s, (volume > 1.0f ? 1.0f : volume) * attenuation * options->soundVolume, pan, pitch);
}

void SoundManager::playSoundFX(const jstring &s, float volume, float pitch)
{
	if (!loaded || options == nullptr || options->soundVolume == 0.0f)
		return;
	// The console-style menus name sounds of their own; 1.2.5 has the click.
	static const std::string kClick = "random.click";
	const bool menuSound = s == "random.action" || s == "random.back";
	play(menuSound ? kClick : static_cast<const std::string &>(s),
		(volume > 1.0f ? 1.0f : volume) * 0.25f * options->soundVolume, 0.0f, pitch);
}

void SoundManager::tryToSetLibraryAndCodecs() {}

#endif // DSI_PLATFORM

#include "net/minecraft/src/SoundManager.h"
#include "platform/Log.h"

#if defined(NO_SOUND)


void *SoundManager::sndSystem = nullptr;
bool  SoundManager::loaded    = false;

SoundManager::SoundManager()
    : soundPoolSounds(), soundPoolStreaming(), soundPoolMusic(), soundVolume(0),
      options(nullptr), rand(), ticksBeforeMusic(0)
{
}

void SoundManager::loadSoundSettings(GameSettings *gamesettings) { options = gamesettings; loaded = false; }
void SoundManager::onSoundOptionsChanged() {}
void SoundManager::closeMinecraft() { loaded = false; }
void SoundManager::addSound(const jstring &s, const std::string &file) { soundPoolSounds.addSound(s, file); }
void SoundManager::addStreaming(const jstring &s, const std::string &file) { soundPoolStreaming.addSound(s, file); }
void SoundManager::addMusic(const jstring &s, const std::string &file) { soundPoolMusic.addSound(s, file); }
void SoundManager::playRandomMusicIfReady() {}
bool SoundManager::playMusicFileNow(const std::string &) { return false; }
void SoundManager::setListenerPosition(EntityLiving *, float) {}
void SoundManager::playStreaming(const jstring &, float, float, float, float, float) {}
void SoundManager::playSound(const jstring &, float, float, float, float, float) {}
void SoundManager::playSoundFX(const jstring &, float, float) {}
void SoundManager::tryToSetLibraryAndCodecs() {}


#else

#include "net/minecraft/src/SoundManager.h"

#include <cmath>
#include <iostream>
#include <vector>
#include <mutex>
#include <algorithm>
#include <cstring>
#include <cstdlib>

#include "SDL.h"

#include "pc/external/stb_vorbis.h"
#include "platform/Resources.h"
#include "platform/audio/VorbisAssetOpen.h"
#include "pc/audio/PcMusicStream.h"

#include "net/minecraft/src/GameSettings.h"
#include "net/minecraft/src/EntityLiving.h"
#include "net/minecraft/src/MathHelper.h"
#include "net/minecraft/src/SoundPoolEntry.h"
#include "platform/audio/AudioAssetFormat.h"
#include "platform/audio/AudioSpatialization.h"
#include "ps2/audio/Ps2AdpcmStreamDecoder.h"

// ─── Internal audio mixer ────────────────────────────────────────────────────

static constexpr int SAMPLE_RATE   = 44100;
static constexpr int CHANNELS      = 2;      // stereo
static constexpr int MAX_SOUNDS    = 32;     // concurrent sound slots

enum class AudioBus
{
    Sound,
    Music,
    Streaming
};

struct AudioChannel
{
    std::vector<float> pcm;    // interleaved L/R samples, normalised [-1,1]
    size_t pos     = 0;
    bool   active  = false;
    bool   looping = false;
    float  volume  = 1.0f;
    float  pitch   = 1.0f;   // resampling not yet implemented; stored for future use
    AudioBus bus   = AudioBus::Sound;
};

static SDL_AudioDeviceID s_device   = 0;
static AudioChannel      s_channels[MAX_SOUNDS];
static std::mutex        s_mutex;
static float             s_soundVolume   = 1.0f;
static float             s_musicVolume   = 1.0f;
static int               s_musicChannel  = -1; // index into s_channels, or -1
static int               s_streamingChannel = -1;
static AudioListenerState s_listener;

static std::vector<float> decodeAdp(const std::string &path);

// Decode an OGG file to float PCM (mono → stereo interleaved, 44100 Hz)
static std::vector<float> decodeOgg(const std::string &path, float pitch)
{
    int channels, sampleRate;
    short *pcmShort = nullptr;
    int samples = platformDecodeVorbis(path, &channels, &sampleRate, &pcmShort);
    if (samples <= 0 || pcmShort == nullptr)
        return {};

    // Resample + convert to float stereo
    std::vector<float> out;
    out.reserve((size_t)samples * 2);
    for (int i = 0; i < samples; i++)
    {
        float l = pcmShort[i * channels + 0] / 32768.0f;
        float r = (channels > 1) ? pcmShort[i * channels + 1] / 32768.0f : l;
        out.push_back(l);
        out.push_back(r);
    }
    free(pcmShort);
    return out;
}

// Decode a WAV file to float PCM stereo
static std::vector<float> decodeWav(const std::string &path)
{
    SDL_AudioSpec spec;
    Uint8 *buf = nullptr;
    Uint32 len = 0;
    // SDL_LoadWAV_RW over the bytes so a pak entry loads the same way a loose
    // file does; PlatformResources::loadFile reads either.
    unsigned int fileBytes = 0;
    unsigned char *fileData = PlatformResources::loadFile(path, &fileBytes);
    if (fileData == nullptr)
        return {};
    SDL_RWops *rw = SDL_RWFromConstMem(fileData, (int)fileBytes);
    const bool loaded = rw != nullptr && SDL_LoadWAV_RW(rw, 1, &spec, &buf, &len) != nullptr;
    std::free(fileData);
    if (!loaded)
        return {};

    SDL_AudioCVT cvt;
    SDL_BuildAudioCVT(&cvt,
        spec.format, spec.channels, spec.freq,
        AUDIO_F32SYS, CHANNELS, SAMPLE_RATE);

    std::vector<Uint8> cvtBuf(len * (cvt.len_mult ? cvt.len_mult : 1));
    std::memcpy(cvtBuf.data(), buf, len);
    SDL_FreeWAV(buf);

    cvt.buf = cvtBuf.data();
    cvt.len = (int)len;
    SDL_ConvertAudio(&cvt);

    size_t floatSamples = cvt.len_cvt / sizeof(float);
    std::vector<float> out(floatSamples);
    std::memcpy(out.data(), cvtBuf.data(), cvt.len_cvt);
    return out;
}

static std::vector<float> loadSound(const std::string &path, float pitch = 1.0f)
{
    if (path.size() >= 4 && path.substr(path.size() - 4) == ".ogg")
        return decodeOgg(path, pitch);
    if (path.size() >= 4 && path.substr(path.size() - 4) == ".wav")
        return decodeWav(path);
    if (audioPathHasExtension(path, ".adp"))
        return decodeAdp(path);
    return {};
}

// The bundled asset archive stores sound effects as APCM ADPCM (.adp).
// Decode the same validated stream format used by the PS2 backend, then
// resample to the PC/Pi mixer rate and expand mono to stereo.
static std::vector<float> decodeAdp(const std::string &path)
{
    unsigned int byteCount = 0;
    unsigned char *raw = PlatformResources::loadFile(path, &byteCount);
    if (raw == nullptr)
        return {};

    Ps2AdpcmStream::Header header{};
    if (!Ps2AdpcmStream::parseHeader(raw, byteCount, header) ||
        header.samplesPerChannel == 0 ||
        header.samplesPerChannel > 44100u * 60u * 30u)
    {
        std::free(raw);
        return {};
    }

    const std::size_t frames = header.samplesPerChannel;
    const std::size_t blocks = (frames + Ps2AdpcmStream::kSamplesPerBlock - 1u) /
                               Ps2AdpcmStream::kSamplesPerBlock;
    const std::size_t channelBytes = blocks * Ps2AdpcmStream::kBlockBytes;
    const std::size_t required = Ps2AdpcmStream::kHeaderBytes +
                                 channelBytes * static_cast<std::size_t>(header.channels);
    if (required > byteCount)
    {
        std::free(raw);
        return {};
    }

    std::vector<std::int16_t> left(frames);
    std::vector<std::int16_t> right;
    if (header.channels == 2)
        right.resize(frames);
    Ps2AdpcmStream::ChannelState leftState{}, rightState{};
    std::int16_t decodedLeft[Ps2AdpcmStream::kSamplesPerBlock]{};
    std::int16_t decodedRight[Ps2AdpcmStream::kSamplesPerBlock]{};

    for (std::size_t block = 0; block < blocks; ++block)
    {
        const std::size_t frameOffset = block * Ps2AdpcmStream::kSamplesPerBlock;
        const std::size_t frameCount = std::min<std::size_t>(
            Ps2AdpcmStream::kSamplesPerBlock, frames - frameOffset);
        const unsigned char *leftBlock = raw + Ps2AdpcmStream::kHeaderBytes +
                                         block * Ps2AdpcmStream::kBlockBytes;
        if (!Ps2AdpcmStream::decodeBlock(leftBlock, leftState, decodedLeft))
        {
            std::free(raw);
            return {};
        }
        const unsigned char *rightBlock = raw + Ps2AdpcmStream::kHeaderBytes +
                                          channelBytes + block * Ps2AdpcmStream::kBlockBytes;
        if (header.channels == 2 &&
            !Ps2AdpcmStream::decodeBlock(rightBlock, rightState, decodedRight))
        {
            std::free(raw);
            return {};
        }
        std::copy_n(decodedLeft, frameCount, left.data() + frameOffset);
        if (header.channels == 2)
            std::copy_n(decodedRight, frameCount, right.data() + frameOffset);
    }
    std::free(raw);

    const std::size_t outputFrames = static_cast<std::size_t>(
        (static_cast<std::uint64_t>(frames) * SAMPLE_RATE + header.sampleRate / 2) /
        header.sampleRate);
    std::vector<float> output(outputFrames * 2u);
    for (std::size_t frame = 0; frame < outputFrames; ++frame)
    {
        const double sourcePosition = static_cast<double>(frame) *
                                      static_cast<double>(header.sampleRate) /
                                      static_cast<double>(SAMPLE_RATE);
        const std::size_t first = std::min<std::size_t>(
            static_cast<std::size_t>(sourcePosition), frames - 1u);
        const std::size_t second = std::min(first + 1u, frames - 1u);
        const float fraction = static_cast<float>(sourcePosition - first);
        const float l0 = left[first] / 32768.0f;
        const float l1 = left[second] / 32768.0f;
        const float leftSample = l0 + (l1 - l0) * fraction;
        const float rightSample = header.channels == 2
            ? (right[first] / 32768.0f) +
              (right[second] / 32768.0f - right[first] / 32768.0f) * fraction
            : leftSample;
        output[frame * 2u] = leftSample;
        output[frame * 2u + 1u] = rightSample;
    }
    return output;
}

// Play decoded PCM on the next free channel; returns channel index or -1
static int playPCM(std::vector<float> pcm, float volume, bool looping, AudioBus bus)
{
    if (pcm.empty()) return -1;
    std::lock_guard<std::mutex> lock(s_mutex);
    for (int i = 0; i < MAX_SOUNDS; i++)
    {
        if (!s_channels[i].active)
        {
            s_channels[i].pcm     = std::move(pcm);
            s_channels[i].pos     = 0;
            s_channels[i].active  = true;
            s_channels[i].looping = looping;
            s_channels[i].volume  = volume;
            s_channels[i].bus     = bus;
            return i;
        }
    }
    return -1;
}

static void stopChannel(int idx, AudioBus expectedBus)
{
    if (idx < 0 || idx >= MAX_SOUNDS) return;
    std::lock_guard<std::mutex> lock(s_mutex);
    if (!s_channels[idx].active || s_channels[idx].bus != expectedBus)
        return;
    s_channels[idx].active = false;
    s_channels[idx].pcm.clear();
    s_channels[idx].pos = 0;
}

// SDL2 audio callback – mixes all active channels into float32 stereo
static void audioCallback(void * /*userdata*/, Uint8 *stream, int len)
{
    float *out   = reinterpret_cast<float *>(stream);
    int   frames = len / (int)(sizeof(float) * CHANNELS);

    std::memset(stream, 0, len);

    float musicVolume = 1.0f;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        musicVolume = s_musicVolume;
        for (auto &ch : s_channels)
        {
            if (!ch.active) continue;
            float busVolume = ch.bus == AudioBus::Music ? s_musicVolume : s_soundVolume;
            float vol = ch.volume * busVolume;

            for (int f = 0; f < frames; f++)
            {
                if (ch.pos + 1 >= ch.pcm.size())
                {
                    if (ch.looping)
                        ch.pos = 0;
                    else
                    {
                        ch.active = false;
                        ch.pcm.clear();
                        break;
                    }
                }
                out[f * 2 + 0] += ch.pcm[ch.pos++] * vol;
                out[f * 2 + 1] += ch.pcm[ch.pos++] * vol;
            }
        }
    }

    PcMusicStream::mix(out, frames, musicVolume);

    // Soft clip to [-1, 1]
    for (int i = 0; i < frames * CHANNELS; i++)
    {
        if      (out[i] >  1.0f) out[i] =  1.0f;
        else if (out[i] < -1.0f) out[i] = -1.0f;
    }
}

// ─── SoundManager static members ─────────────────────────────────────────────

void *SoundManager::sndSystem = nullptr;
bool  SoundManager::loaded    = false;

// ─── SoundManager implementation ─────────────────────────────────────────────

SoundManager::SoundManager() :
    soundPoolSounds(),
    soundPoolStreaming(),
    soundPoolMusic(),
    soundVolume(0),
    options(nullptr),
    rand(),
    ticksBeforeMusic(rand.nextInt(12000))
{
}

void SoundManager::loadSoundSettings(GameSettings *gamesettings)
{
    soundPoolStreaming.motionX = false;
    options = gamesettings;

    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_soundVolume = gamesettings ? gamesettings->soundVolume : 1.0f;
        s_musicVolume = gamesettings ? gamesettings->musicVolume : 1.0f;
    }

    if (!loaded && (gamesettings == nullptr || gamesettings->soundVolume != 0.0f || gamesettings->musicVolume != 0.0f))
        tryToSetLibraryAndCodecs();
}

void SoundManager::tryToSetLibraryAndCodecs()
{
    if (loaded) return;

    SDL_AudioSpec want{}, have{};
    want.freq     = SAMPLE_RATE;
    want.format   = AUDIO_F32SYS;
    want.channels = CHANNELS;
    want.samples  = 1024;
    want.callback = audioCallback;

    s_device = SDL_OpenAudioDevice(nullptr, 0, &want, &have, 0);
    if (s_device == 0)
    {
        MC_LOG_ERROR("audio", "SDL_OpenAudioDevice failed: %s\n", SDL_GetError());
        return;
    }
    SDL_PauseAudioDevice(s_device, 0); // start playback
    loaded = true;
}

void SoundManager::onSoundOptionsChanged()
{
    if (!loaded && options && (options->soundVolume != 0.0f || options->musicVolume != 0.0f))
        tryToSetLibraryAndCodecs();

    if (!loaded) return;

    float musicVolume = options ? options->musicVolume : 1.0f;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_soundVolume = options ? options->soundVolume : 1.0f;
        s_musicVolume = musicVolume;
    }

    // Match Java: setting Music to zero stops only ambient background music.
    // Records/streaming remain on the Sound bus.
    if (musicVolume == 0.0f)
    {
        PcMusicStream::stop();
        if (s_musicChannel >= 0)
            stopChannel(s_musicChannel, AudioBus::Music);
    }
}

void SoundManager::closeMinecraft()
{
    PcMusicStream::stop();
    if (s_device)
    {
        SDL_PauseAudioDevice(s_device, 1);
        SDL_CloseAudioDevice(s_device);
        s_device = 0;
    }

    {
        std::lock_guard<std::mutex> lock(s_mutex);
        for (auto &ch : s_channels)
        {
            ch.active = false;
            ch.looping = false;
            ch.pos = 0;
            std::vector<float>().swap(ch.pcm);
        }
        s_musicChannel = -1;
        s_streamingChannel = -1;
    }

    loaded = false;
}

void SoundManager::addSound(const jstring &s, const std::string &file)
{
    if (audioPathHasExtension(file, ".ogg") || audioPathHasExtension(file, ".wav") ||
        audioPathHasExtension(file, ".adp"))
        soundPoolSounds.addSound(s, file);
}

void SoundManager::addStreaming(const jstring &s, const std::string &file)
{
    if (audioPathHasExtension(file, ".ogg") || audioPathHasExtension(file, ".wav"))
        soundPoolStreaming.addSound(s, file);
}

void SoundManager::addMusic(const jstring &s, const std::string &file)
{
    if (audioPathHasExtension(file, ".ogg") || audioPathHasExtension(file, ".wav") ||
        audioPathHasExtension(file, ".pcm"))
        soundPoolMusic.addSound(s, file);
}

bool SoundManager::playMusicFileNow(const std::string &file)
{
    if (!loaded || !options || options->musicVolume == 0.0f)
        return false;

    {
        std::lock_guard<std::mutex> lock(s_mutex);
        if (s_streamingChannel >= 0 && s_channels[s_streamingChannel].active
            && s_channels[s_streamingChannel].bus == AudioBus::Streaming)
            return false;
    }

    if (PcMusicStream::active())
        return false;

    if (audioPathHasExtension(file, ".ogg") || audioPathHasExtension(file, ".pcm"))
    {
        if (s_musicChannel >= 0)
            stopChannel(s_musicChannel, AudioBus::Music);
        s_musicChannel = -1;
        if (!PcMusicStream::start(file))
            return false;
    }
    else
    {
        std::vector<float> pcm = loadSound(file);
        if (pcm.empty())
            return false;
        if (s_musicChannel >= 0)
            stopChannel(s_musicChannel, AudioBus::Music);
        const int channel = playPCM(std::move(pcm), 1.0f, false, AudioBus::Music);
        if (channel < 0)
            return false;
        s_musicChannel = channel;
    }

    ticksBeforeMusic = rand.nextInt(12000) + 12000;
    return true;
}

void SoundManager::playRandomMusicIfReady()
{
    if (!loaded || !options || options->musicVolume == 0.0f)
        return;

    bool channelMusicPlaying = false;
    bool streamingPlaying = false;
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        channelMusicPlaying = s_musicChannel >= 0 && s_channels[s_musicChannel].active
            && s_channels[s_musicChannel].bus == AudioBus::Music;
        streamingPlaying = s_streamingChannel >= 0 && s_channels[s_streamingChannel].active
            && s_channels[s_streamingChannel].bus == AudioBus::Streaming;
    }

    if (PcMusicStream::active() || channelMusicPlaying || streamingPlaying)
        return;

    if (ticksBeforeMusic > 0)
    {
        ticksBeforeMusic--;
        return;
    }

    SoundPoolEntry *entry = soundPoolMusic.getRandomSound();
    ticksBeforeMusic = rand.nextInt(12000) + 12000;
    if (entry == nullptr)
        return;

    if (audioPathHasExtension(entry->soundUrl, ".ogg") ||
        audioPathHasExtension(entry->soundUrl, ".pcm"))
    {
        PcMusicStream::start(entry->soundUrl);
        s_musicChannel = -1;
        return;
    }

    auto pcm = loadSound(entry->soundUrl);
    s_musicChannel = playPCM(std::move(pcm), 1.0f, false, AudioBus::Music);
}

void SoundManager::setListenerPosition(EntityLiving *entityliving, float f)
{
    if (!loaded || !options || options->soundVolume == 0.0f) return;
    updateAudioListener(s_listener, entityliving, f);
}

void SoundManager::playStreaming(const jstring &s, float f, float f1, float f2, float f3, float f4)
{
    if (!loaded || !options || (options->soundVolume == 0.0f && !s.empty())) return;

    // Java uses a distinct source named "streaming".
    if (s_streamingChannel >= 0)
        stopChannel(s_streamingChannel, AudioBus::Streaming);
    s_streamingChannel = -1;

    if (s.empty()) return;

    SoundPoolEntry *entry = soundPoolStreaming.getRandomSoundFromSoundPool(s);
    if (entry != nullptr && f3 > 0.0f)
    {
        const float attenuation = audioStreamingAttenuation(s_listener, f, f1, f2);
        if (attenuation <= 0.0f)
            return;

        // A record/stream temporarily replaces ambient background music.
        PcMusicStream::stop();
        if (s_musicChannel >= 0)
            stopChannel(s_musicChannel, AudioBus::Music);
        s_musicChannel = -1;
        ticksBeforeMusic = rand.nextInt(12000) + 12000;

        auto pcm = loadSound(entry->soundUrl, f4);
        s_streamingChannel = playPCM(std::move(pcm), 0.5f * attenuation, false, AudioBus::Streaming);
    }
}

void SoundManager::playSound(const jstring &s, float f, float f1, float f2, float f3, float f4)
{
    if (!loaded || !options || options->soundVolume == 0.0f) return;

    SoundPoolEntry *entry = soundPoolSounds.getRandomSoundFromSoundPool(s);
    if (entry != nullptr && f3 > 0.0f)
    {
        const float attenuation = audioSpatialAttenuation(s_listener, f, f1, f2, f3);
        if (attenuation <= 0.0f)
            return;

        const float vol = std::min(f3, 1.0f) * attenuation;
        auto pcm = loadSound(entry->soundUrl, f4);
        playPCM(std::move(pcm), vol, false, AudioBus::Sound);
    }
}

void SoundManager::playSoundFX(const jstring &s, float f, float f1)
{
    if (!loaded || !options || options->soundVolume == 0.0f) return;

    SoundPoolEntry *entry = soundPoolSounds.getRandomSoundFromSoundPool(s);
    if (entry != nullptr)
    {
        float vol = (f > 1.0f ? 1.0f : f) * 0.25f;
        auto pcm = loadSound(entry->soundUrl, f1);
        playPCM(std::move(pcm), vol, false, AudioBus::Sound);
    }
}

#endif

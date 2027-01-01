#include "pc/audio/PcMusicStream.h"

#include "pc/external/stb_vorbis.h"
#include "platform/audio/VorbisAssetOpen.h"
#include "platform/Resources.h"
#include "platform/audio/AudioAssetFormat.h"

#include <algorithm>
#include <array>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <limits>
#include <mutex>
#include <string>
#include <thread>

namespace
{
constexpr int kOutputSampleRate = 44100;
constexpr int kRawPcmSampleRate = 22050;
constexpr int kDecodeFrames = 4096;
constexpr std::size_t kRingSamples = static_cast<std::size_t>(kOutputSampleRate) * 2u;

std::array<float, kRingSamples> s_ring{};
std::size_t s_read = 0;
std::size_t s_write = 0;
std::size_t s_count = 0;
bool s_stop = false;
bool s_running = false;
bool s_eof = false;
std::thread s_thread;
std::mutex s_mutex;
std::condition_variable s_condition;

bool validateOgg(const std::string &path)
{
    int error = 0;
    stb_vorbis *vorbis = platformOpenVorbis(path, &error);
    if (vorbis == nullptr)
        return false;
    const stb_vorbis_info info = stb_vorbis_get_info(vorbis);
    stb_vorbis_close(vorbis);
    return info.channels >= 1 && info.channels <= 2 && info.sample_rate == kOutputSampleRate;
}

bool validateRawPcm(const std::string &path)
{
    // The bundled PS2 music assets are headerless signed 16-bit little-endian,
    // mono PCM at 22,050 Hz. A complete sample must be exactly two bytes.
    const long bytes = PlatformResources::fileSize(path);
    return bytes >= 2 && (bytes % 2) == 0 &&
           static_cast<unsigned long>(bytes) <=
               static_cast<unsigned long>(std::numeric_limits<std::uint32_t>::max());
}

bool pushStereo(const float *samples, std::size_t sampleCount)
{
    std::size_t source = 0;
    while (source < sampleCount)
    {
        std::unique_lock<std::mutex> lock(s_mutex);
        s_condition.wait(lock, [] { return s_stop || s_count < kRingSamples; });
        if (s_stop)
            return false;

        const std::size_t freeSamples = kRingSamples - s_count;
        const std::size_t contiguous = std::min(freeSamples, kRingSamples - s_write);
        const std::size_t copyCount = std::min(contiguous, sampleCount - source);
        std::copy_n(samples + source, copyCount, s_ring.data() + s_write);
        s_write = (s_write + copyCount) % kRingSamples;
        s_count += copyCount;
        source += copyCount;
    }
    return true;
}

void finishDecoder()
{
    std::lock_guard<std::mutex> lock(s_mutex);
    s_eof = true;
    if (s_count == 0)
        s_running = false;
}

void decodeRawPcm(const std::string &path)
{
    unsigned int byteCount = 0;
    unsigned char *raw = PlatformResources::loadFile(path, &byteCount);
    if (raw == nullptr || byteCount < 2 || (byteCount % 2u) != 0u)
    {
        std::free(raw);
        finishDecoder();
        return;
    }

    std::array<float, kDecodeFrames * 4> stereo{};
    const std::size_t totalFrames = byteCount / 2u;
    std::size_t frame = 0;
    while (frame < totalFrames)
    {
        const std::size_t frames = std::min<std::size_t>(kDecodeFrames, totalFrames - frame);
        for (std::size_t i = 0; i < frames; ++i)
        {
            const std::size_t offset = (frame + i) * 2u;
            const std::uint16_t bits =
                static_cast<std::uint16_t>(raw[offset]) |
                (static_cast<std::uint16_t>(raw[offset + 1u]) << 8);
            const std::int16_t sample = static_cast<std::int16_t>(bits);
            const float value = static_cast<float>(sample) / 32768.0f;
            // Duplicate each 22,050 Hz source frame to produce 44,100 Hz
            // output without changing pitch or playback duration.
            const std::size_t out = i * 4u;
            stereo[out] = value;
            stereo[out + 1u] = value;
            stereo[out + 2u] = value;
            stereo[out + 3u] = value;
        }
        if (!pushStereo(stereo.data(), frames * 4u))
            break;
        frame += frames;
    }

    std::free(raw);
    finishDecoder();
}

void decoderThread(std::string path)
{
    if (audioPathHasExtension(path, ".pcm"))
    {
        decodeRawPcm(path);
        return;
    }

    int error = 0;
    stb_vorbis *vorbis = platformOpenVorbis(path, &error);
    if (vorbis == nullptr)
    {
        finishDecoder();
        return;
    }

    const stb_vorbis_info info = stb_vorbis_get_info(vorbis);
    std::array<float, kDecodeFrames * 2> decoded{};
    std::array<float, kDecodeFrames * 2> stereo{};

    for (;;)
    {
        const int sourceChannels = info.channels;
        const int frames = stb_vorbis_get_samples_float_interleaved(
            vorbis, sourceChannels, decoded.data(), kDecodeFrames * sourceChannels);
        if (frames <= 0)
            break;

        for (int frame = 0; frame < frames; ++frame)
        {
            const float left = decoded[static_cast<std::size_t>(frame * sourceChannels)];
            const float right = sourceChannels > 1
                ? decoded[static_cast<std::size_t>(frame * sourceChannels + 1)]
                : left;
            stereo[static_cast<std::size_t>(frame * 2)] = left;
            stereo[static_cast<std::size_t>(frame * 2 + 1)] = right;
        }

        if (!pushStereo(stereo.data(), static_cast<std::size_t>(frames) * 2u))
            break;
    }

    stb_vorbis_close(vorbis);
    finishDecoder();
}
}

namespace PcMusicStream
{
bool start(const std::string &path)
{
    const bool isPcm = audioPathHasExtension(path, ".pcm");
    if (isPcm ? !validateRawPcm(path) : !validateOgg(path))
        return false;

    stop();
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_read = 0;
        s_write = 0;
        s_count = 0;
        s_stop = false;
        s_eof = false;
        s_running = true;
    }
    s_thread = std::thread(decoderThread, path);
    return true;
}

void stop()
{
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_stop = true;
    }
    s_condition.notify_all();
    if (s_thread.joinable())
        s_thread.join();
    {
        std::lock_guard<std::mutex> lock(s_mutex);
        s_read = 0;
        s_write = 0;
        s_count = 0;
        s_stop = false;
        s_eof = false;
        s_running = false;
    }
}

bool active()
{
    std::lock_guard<std::mutex> lock(s_mutex);
    return s_running || s_count > 0;
}

void mix(float *stereoOutput, int frames, float volume)
{
    if (stereoOutput == nullptr || frames <= 0 || volume <= 0.0f)
        return;

    std::lock_guard<std::mutex> lock(s_mutex);
    const std::size_t requested = static_cast<std::size_t>(frames) * 2u;
    const std::size_t available = std::min(requested, s_count);
    for (std::size_t i = 0; i < available; ++i)
    {
        stereoOutput[i] += s_ring[s_read] * volume;
        s_read = (s_read + 1) % kRingSamples;
    }
    s_count -= available;
    if (s_eof && s_count == 0)
        s_running = false;
    s_condition.notify_one();
}
}

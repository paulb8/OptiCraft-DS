#pragma once

#include <cstddef>
#include <cstdint>

// Convert headerless mono signed 16-bit little-endian PCM at 22,050 Hz to
// interleaved stereo float samples at 44,100 Hz. Each source frame is repeated
// twice; this preserves duration and pitch while matching the SDL mixer rate.
namespace PcRawPcm
{
inline std::size_t decodeMonoS16LeTo44100Stereo(
    const std::uint8_t *input,
    std::size_t inputBytes,
    float *output,
    std::size_t outputFloatCapacity)
{
    if (input == nullptr || output == nullptr || inputBytes == 0 ||
        (inputBytes & 1u) != 0u)
        return 0;

    const std::size_t frames = inputBytes / 2u;
    if (frames > outputFloatCapacity / 4u)
        return 0;

    for (std::size_t frame = 0; frame < frames; ++frame)
    {
        const std::uint16_t bits =
            static_cast<std::uint16_t>(input[frame * 2u]) |
            (static_cast<std::uint16_t>(input[frame * 2u + 1u]) << 8u);
        const std::int32_t signedSample = bits < 0x8000u
            ? static_cast<std::int32_t>(bits)
            : static_cast<std::int32_t>(bits) - 0x10000;
        const float value = static_cast<float>(signedSample) / 32768.0f;
        const std::size_t out = frame * 4u;
        output[out] = value;
        output[out + 1u] = value;
        output[out + 2u] = value;
        output[out + 3u] = value;
    }
    return frames;
}
}

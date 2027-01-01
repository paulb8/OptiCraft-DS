#include "ps2/audio/Ps2AdpcmStreamDecoder.h"

#include <array>
#include <cstdint>
#include <cstdio>

static void writeLe32(std::uint8_t *out, std::uint32_t value)
{
    out[0] = static_cast<std::uint8_t>(value);
    out[1] = static_cast<std::uint8_t>(value >> 8);
    out[2] = static_cast<std::uint8_t>(value >> 16);
    out[3] = static_cast<std::uint8_t>(value >> 24);
}

int main()
{
    std::array<std::uint8_t, 16> headerBytes{};
    headerBytes[0] = 'A'; headerBytes[1] = 'P';
    headerBytes[2] = 'C'; headerBytes[3] = 'M';
    headerBytes[4] = 1; headerBytes[5] = 1;
    writeLe32(headerBytes.data() + 8, 1882);
    writeLe32(headerBytes.data() + 12, 28);

    Ps2AdpcmStream::Header header{};
    if (!Ps2AdpcmStream::parseHeader(headerBytes.data(), headerBytes.size(), header) ||
        header.channels != 1 || header.sampleRate != 22050 ||
        header.samplesPerChannel != 28)
        return 1;

    auto invalid = headerBytes;
    invalid[0] = 'X';
    if (Ps2AdpcmStream::parseHeader(invalid.data(), invalid.size(), header))
        return 2;
    if (Ps2AdpcmStream::parseHeader(headerBytes.data(), 15, header))
        return 6;

    invalid = headerBytes;
    invalid[5] = 3;
    if (Ps2AdpcmStream::parseHeader(invalid.data(), invalid.size(), header))
        return 7;

    invalid = headerBytes;
    writeLe32(invalid.data() + 8, 0);
    if (Ps2AdpcmStream::parseHeader(invalid.data(), invalid.size(), header))
        return 8;

    invalid = headerBytes;
    writeLe32(invalid.data() + 12, 0);
    if (Ps2AdpcmStream::parseHeader(invalid.data(), invalid.size(), header))
        return 9;

    invalid = headerBytes;
    writeLe32(invalid.data() + 8, 1);
    if (Ps2AdpcmStream::parseHeader(invalid.data(), invalid.size(), header))
        return 10;

    std::array<std::uint8_t, 16> block{};
    std::array<std::int16_t, 28> decoded{};
    Ps2AdpcmStream::ChannelState state{};
    if (!Ps2AdpcmStream::decodeBlock(block.data(), state, decoded.data()))
        return 3;
    for (std::int16_t sample : decoded)
        if (sample != 0) return 4;

    block[0] = 0x50;
    if (Ps2AdpcmStream::decodeBlock(block.data(), state, decoded.data()))
        return 5;
    block[0] = 0x0d;
    if (Ps2AdpcmStream::decodeBlock(block.data(), state, decoded.data()))
        return 11;
    if (Ps2AdpcmStream::decodeBlock(nullptr, state, decoded.data()) ||
        Ps2AdpcmStream::decodeBlock(block.data(), state, nullptr))
        return 12;

    std::puts("APCM decoder tests passed");
    return 0;
}

#include "pc/audio/PcRawPcm.h"

#include <array>
#include <cassert>
#include <cstdint>

int main()
{
    const std::array<std::uint8_t, 6> input{
        0x00, 0x80, // -32768
        0xff, 0x7f, // +32767
        0x00, 0x00  // 0
    };
    std::array<float, 12> output{};
    const std::size_t frames = PcRawPcm::decodeMonoS16LeTo44100Stereo(
        input.data(), input.size(), output.data(), output.size());
    assert(frames == 3);
    assert(output[0] == -1.0f && output[1] == -1.0f);
    assert(output[2] == -1.0f && output[3] == -1.0f);
    const float positive = 32767.0f / 32768.0f;
    assert(output[4] == positive && output[5] == positive);
    assert(output[6] == positive && output[7] == positive);
    assert(output[8] == 0.0f && output[9] == 0.0f);
    assert(output[10] == 0.0f && output[11] == 0.0f);

    assert(PcRawPcm::decodeMonoS16LeTo44100Stereo(
        input.data(), 5, output.data(), output.size()) == 0);
    assert(PcRawPcm::decodeMonoS16LeTo44100Stereo(
        input.data(), input.size(), output.data(), 11) == 0);
    assert(PcRawPcm::decodeMonoS16LeTo44100Stereo(
        nullptr, input.size(), output.data(), output.size()) == 0);
    return 0;
}

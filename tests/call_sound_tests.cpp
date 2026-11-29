#include "call_sound.h"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <stdexcept>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

template <class T> T read(const std::vector<char>& wav, std::size_t at) {
    T value;
    std::memcpy(&value, wav.data() + at, sizeof(T));
    return value;
}

double check(bool grand) {
    const auto& wav = table::call_sound(grand);
    require(wav.size() > 44 && std::memcmp(wav.data(), "RIFF", 4) == 0 && std::memcmp(wav.data() + 8, "WAVEfmt ", 8) == 0,
            "Missing WAV header");
    require(read<std::uint32_t>(wav, 4) == wav.size() - 8 && read<std::uint32_t>(wav, 40) == wav.size() - 44,
            "Inconsistent WAV chunk sizes");
    require(read<std::uint16_t>(wav, 20) == 1 && read<std::uint16_t>(wav, 22) == 1 &&
                read<std::uint32_t>(wav, 24) == 22050 && read<std::uint16_t>(wav, 34) == 16,
            "Expected 22.05 kHz mono 16-bit PCM");
    int peak = 0;
    const std::size_t samples = (wav.size() - 44) / 2;
    for (std::size_t i = 0; i < samples; ++i)
        peak = std::max(peak, std::abs(static_cast<int>(read<std::int16_t>(wav, 44 + 2 * i))));
    require(peak > 16000 && peak < 20000, "The chime should sit near -5 dB without clipping");
    require(std::abs(read<std::int16_t>(wav, wav.size() - 2)) < 64, "The sound must fade out instead of clicking");
    return samples / 22050.;
}
} // namespace

int main() {
    try {
        const double pledge = check(false), grand = check(true);
        require(pledge > 1 && grand > pledge, "Grand Peyman should ring longer than Peyman");
        require(&table::call_sound(true) == &table::call_sound(true), "The sound image must stay alive while it plays");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

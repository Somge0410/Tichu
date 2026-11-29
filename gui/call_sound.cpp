#include "call_sound.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace table {
namespace {
constexpr int rate = 22050;
constexpr double pi = 3.14159265358979;

// One struck bell: slightly inharmonic partials that fade faster the higher they are.
void strike(std::vector<double>& out, double start, double pitch, double gain, double decay) {
    static constexpr double partials[][2] = {{1., 1.}, {2.01, .45}, {3.02, .22}, {4.23, .11}};
    const auto first = static_cast<std::size_t>(start * rate);
    for (std::size_t i = first; i < out.size(); ++i) {
        const double t = static_cast<double>(i - first) / rate;
        const double attack = std::min(1., t / .004);
        double sample = 0;
        for (const auto& [ratio, amplitude] : partials)
            sample += amplitude * std::exp(-t * decay * (.7 + .3 * ratio)) * std::sin(2 * pi * pitch * ratio * t);
        out[i] += gain * attack * sample;
    }
}

// A low gong whose close partials beat against each other while it swells and fades.
void gong(std::vector<double>& out, double pitch, double gain) {
    static constexpr double partials[][2] = {{1., 1.}, {1.007, .55}, {1.52, .5}, {2.09, .32}, {2.71, .2}, {3.36, .12}};
    for (std::size_t i = 0; i < out.size(); ++i) {
        const double t = static_cast<double>(i) / rate;
        const double swell = std::min(1., t / .025) * std::exp(-t * 1.5);
        double sample = 0;
        for (const auto& [ratio, amplitude] : partials)
            sample += amplitude * std::exp(-t * .35 * ratio) * std::sin(2 * pi * pitch * ratio * t);
        out[i] += gain * swell * sample;
    }
}

template <class T> void put(std::vector<char>& wav, T value) {
    char bytes[sizeof(T)];
    std::memcpy(bytes, &value, sizeof(T));
    wav.insert(wav.end(), bytes, bytes + sizeof(T));
}

std::vector<char> render(bool grand) {
    std::vector<double> mix(static_cast<std::size_t>((grand ? 2.4 : 1.3) * rate));
    if (grand) {
        gong(mix, 98., .9);
        strike(mix, .14, 880., .32, 4.);
        strike(mix, .30, 1318.5, .28, 4.);
        strike(mix, .46, 1760., .24, 4.5);
    } else {
        strike(mix, 0., 880., .5, 4.5);
        strike(mix, .17, 1318.5, .42, 4.5);
    }
    double peak = 0;
    for (double x : mix) peak = std::max(peak, std::abs(x));
    const double scale = peak > 0 ? .55 * 32767 / peak : 0;
    // Fade the last 40 ms so playback never ends on a click.
    const auto fade = static_cast<std::size_t>(.04 * rate);
    std::vector<char> wav;
    const auto data_bytes = static_cast<std::uint32_t>(mix.size() * 2);
    wav.insert(wav.end(), {'R', 'I', 'F', 'F'});
    put<std::uint32_t>(wav, 36 + data_bytes);
    wav.insert(wav.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
    put<std::uint32_t>(wav, 16);
    put<std::uint16_t>(wav, 1);  // PCM
    put<std::uint16_t>(wav, 1);  // mono
    put<std::uint32_t>(wav, rate);
    put<std::uint32_t>(wav, rate * 2);
    put<std::uint16_t>(wav, 2);
    put<std::uint16_t>(wav, 16);
    wav.insert(wav.end(), {'d', 'a', 't', 'a'});
    put<std::uint32_t>(wav, data_bytes);
    for (std::size_t i = 0; i < mix.size(); ++i) {
        const double tail = i + fade > mix.size() ? static_cast<double>(mix.size() - i) / fade : 1.;
        put<std::int16_t>(wav, static_cast<std::int16_t>(std::lround(mix[i] * scale * tail)));
    }
    return wav;
}
} // namespace

const std::vector<char>& call_sound(bool grand) {
    static const std::vector<char> pledge = render(false), grand_pledge = render(true);
    return grand ? grand_pledge : pledge;
}

void play_call_sound(bool grand) {
    PlaySoundW(reinterpret_cast<LPCWSTR>(call_sound(grand).data()), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}
} // namespace table

#pragma once

#include <vector>

namespace table {
// A complete 16-bit mono WAV image: a bell chime for Peymān, a gong under the chime for Grand Peymān.
const std::vector<char>& call_sound(bool grand);
// Starts the sound asynchronously. A newer call interrupts one still playing.
void play_call_sound(bool grand);
} // namespace table

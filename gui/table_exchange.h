#pragma once

#include "types.h"
#include <algorithm>
#include <array>

namespace table {
// Each wave sends one card from every seat, in the engine's exchange-slot order.
struct ExchangeFrame {
    explicit ExchangeFrame(float phase)
        : slot(std::min(2, static_cast<int>(phase))),
          // Each wave pauses briefly, flies, then rests so the received card can be read in place.
          travel(std::clamp((phase - slot - .06f) / .66f, 0.f, 1.f)) {}

    PlayerID recipient(PlayerID from) const { return (from + 3 - slot) % 4; }

    CardStack face(PlayerID from, const std::array<CardStack, 3>& given,
                   const std::array<CardStack, 3>& received) const {
        if (from == 0) return given[slot];
        return recipient(from) == 0 ? received[3 - from] : 0;
    }

    CardStack hand(CardStack final_hand, const std::array<CardStack, 3>& given,
                   const std::array<CardStack, 3>& received) const {
        for (int i = slot; i < 3; ++i) {
            // The sender opposite this exchange direction has receipt index 2 - i.
            if (i > slot || travel < 1) final_hand &= ~received[2 - i];
            if (i > slot || travel == 0) final_hand |= given[i];
        }
        return final_hand;
    }

    int slot;
    float travel;
};
} // namespace table

#pragma once

#include "game_state.h"

enum class MoveOpportunity { Turn, Bomb };
enum class CallWindow { FirstEight, BeforeExchange, BeforeAction };

// A controller sees the same filtered history as its seat. Self is seat 0,
// partner is 2. References passed to a callback are borrowed for that call.
class MovePolicy {
public:
    virtual ~MovePolicy() = default;
    // Return an index into legal. An empty move represents a pass or a declined bomb.
    virtual std::size_t choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                                    MoveOpportunity window, bool can_call_peyman) = 0;
};

class PlayerController : public MovePolicy {
public:
    virtual void on_event(const GameKnowlege&, const GameEvent&) {}
    // One physical card each for relative seats 3, 2, 1, in that order.
    virtual std::array<CardStack, 3> choose_exchange(const GameKnowlege& view) = 0;
    // FirstEight offers Grand Peyman. BeforeAction also runs during bomb checks.
    virtual bool call_peyman(const GameKnowlege& view, CallWindow window) = 0;
    // A player may skip the Mahjong wish. The Dragon must go to relative seat 1 or 3.
    virtual std::optional<CardType> choose_wish(const GameKnowlege& view) = 0;
    virtual PlayerID choose_dragon_recipient(const GameKnowlege& view) = 0;
};

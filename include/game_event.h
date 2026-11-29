#pragma once

#include "types.h"

#include <variant>

enum class CardMoveReason {
    Deal,
    Exchange,
    Play,
    Bomb,
    TrickCollection
};

struct CardsMoved {
    Locations from = Locations::Unkown;
    Locations to = Locations::Unkown;
    // Private transfers are redacted to an empty move for other players.
    // count remains available even when the card identities are hidden.
    MoveInfo move;
    int count = 0;
    CardMoveReason reason = CardMoveReason::Deal;
    PlayerID player = -1;
};

struct Passed { PlayerID player; };
struct PeymanCalled { PlayerID player; };
struct GrandPeymanCalled { PlayerID player; };
struct WishChosen { PlayerID player; CardType rank; };
struct TurnChanged { PlayerID player; };
struct RoundStarted { Standings standings; };
struct RoundScored { Standings points; };

using GameEvent = std::variant<CardsMoved, Passed, PeymanCalled, GrandPeymanCalled,
    WishChosen, TurnChanged, RoundStarted, RoundScored>;

constexpr bool is_card_play(CardMoveReason reason) {
    return reason == CardMoveReason::Play || reason == CardMoveReason::Bomb;
}

// Filters private information and rotates player/team identities so self is 0.
GameEvent event_for_player(const GameEvent& event, PlayerID player);
void print_game_event(const GameEvent& event, const Standings& standings);

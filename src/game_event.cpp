#include "game_event.h"

#include "cards.h"
#include "game_state.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <type_traits>

namespace {
PlayerID relative_player(PlayerID player, PlayerID viewer) {
    return player < 0 ? player : (player - viewer + 4) % 4;
}

Locations relative_location(Locations location, PlayerID viewer) {
    const int value = static_cast<int>(location);
    if (value >= Locations::P0Hand && value <= Locations::P3Hand) {
        return static_cast<Locations>(relative_player(value - Locations::P0Hand, viewer) + Locations::P0Hand);
    }
    if (value >= Locations::P0Bank && value <= Locations::P3Bank) {
        return static_cast<Locations>(relative_player(value - Locations::P0Bank, viewer) + Locations::P0Bank);
    }
    return location;
}

void print_round_audit(const GameKnowlege& state, const RoundScored& score) {
    int card_points_total = 0;
    for (int location = Locations::P0Hand; location <= Locations::P3Bank; ++location) {
        card_points_total += state.get_points_in_Location(static_cast<Locations>(location));
    }
    const auto bonuses = state.get_declaration_points();
    const auto peyman = state.get_peyman();
    const auto grand_peyman = state.get_grand_peyman();
    const auto standings = state.get_standings();
    std::cout << "Round audit: card points=" << card_points_total
        << ", double win=" << state.is_double_win()
        << ", card delta=(" << score.points[0] - bonuses[0] << ',' << score.points[1] - bonuses[1]
        << u8"), Peymān calls=" << std::count(peyman.begin(), peyman.end(), true)
        << u8", Grand Peymān calls=" << std::count(grand_peyman.begin(), grand_peyman.end(), true)
        << ", final delta=(" << score.points[0] << ',' << score.points[1]
        << "), standings=(" << standings[0] << ',' << standings[1] << ")\n";
}
}

GameEvent event_for_player(const GameEvent& event, PlayerID player) {
    if (player < 0 || player >= 4) throw std::out_of_range("Invalid player");
    return std::visit([player](auto value) -> GameEvent {
        using Event = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<Event, CardsMoved>) {
            const bool private_deal = value.reason == CardMoveReason::Deal && value.to != player;
            const bool private_exchange = value.reason == CardMoveReason::Exchange &&
                value.from != player && value.to != player;
            if (private_deal || private_exchange) value.move = {};
            value.from = relative_location(value.from, player);
            value.to = relative_location(value.to, player);
            value.player = relative_player(value.player, player);
        }
        else if constexpr (std::is_same_v<Event, RoundStarted>) {
            if (player % 2 != 0) std::swap(value.standings[0], value.standings[1]);
        }
        else if constexpr (std::is_same_v<Event, RoundScored>) {
            if (player % 2 != 0) std::swap(value.points[0], value.points[1]);
        }
        else {
            value.player = relative_player(value.player, player);
        }
        return value;
    }, event);
}

void print_game_event(const GameEvent& event, const Standings& standings) {
    std::visit([&](const auto& value) {
        using Event = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<Event, CardsMoved>) {
            std::cout << "Giving  cards to " << get_location_name(value.to) << '\n';
            std::cout << "Cards: ";
            if (value.to == Locations::Table && is_card_play(value.reason)) {
                print(value.move);
            }
            else {
                print(value.move.cards & CARD_BITS_MASK);
            }
            std::cout << '\n';
        }
        else if constexpr (std::is_same_v<Event, Passed>) {
            std::cout << "Player " << value.player << " passes.\n";
        }
        else if constexpr (std::is_same_v<Event, PeymanCalled>) {
            std::cout << "Player " << value.player << u8" called Peymān!\n";
        }
        else if constexpr (std::is_same_v<Event, GrandPeymanCalled>) {
            std::cout << "Player " << value.player << u8" called Grand Peymān!\n";
        }
        else if constexpr (std::is_same_v<Event, WishChosen>) {
            std::cout << "Player " << value.player << " wishes for rank "
                << static_cast<int>(value.rank) << ".\n";
        }
        else if constexpr (std::is_same_v<Event, TurnChanged>) {
            std::cout << "It's now Player " << value.player << "'s turn.\n";
        }
        else if constexpr (std::is_same_v<Event, RoundStarted>) {
            std::cout << "Round started.\n";
        }
        else if constexpr (std::is_same_v<Event, RoundScored>) {
            std::cout << "Round finished. Standings: Team 1 = " << standings[0]
                << ", Team 2 = " << standings[1] << '\n';
        }
    }, event);
}

void GameKnowlege::print_history(std::size_t first_event) const {
    if (first_event >= history.size()) return;

    // RoundStarted contains the opening scores and resets the round state.
    std::size_t round_start = first_event;
    while (round_start > 0 && !std::holds_alternative<RoundStarted>(history[round_start])) {
        --round_start;
    }
    GameKnowlege replay;
    for (std::size_t i = round_start; i < first_event; ++i) replay.update_state(history[i]);

    for (std::size_t i = first_event; i < history.size(); ++i) {
        const GameEvent& event = history[i];
        const auto* moved = std::get_if<CardsMoved>(&event);
        const auto previous_wish = replay.get_wish();
        if (moved && moved->reason == CardMoveReason::TrickCollection &&
            (replay.get_table_face().cards & cardBit(Cards::Dragon))) {
            std::cout << u8"Azhdah\u0101 won! Giving cards to Player " << moved->to - Locations::P0Bank << '\n';
        }

        replay.update_state(event);
        print_game_event(event, replay.get_standings());
        if (previous_wish && moved && is_card_play(moved->reason) && !replay.get_wish()) {
            std::cout << "Player " << moved->player << " fulfills the wish for rank "
                << static_cast<int>(*previous_wish) << ".\n";
        }
        if (const auto* score = std::get_if<RoundScored>(&event)) print_round_audit(replay, *score);
    }
}

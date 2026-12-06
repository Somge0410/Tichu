#include "game.h"

#include "cards.h"

#include <algorithm>
#include <chrono>
#include <iostream>
#include <iterator>
#include <stdexcept>

Game::Game(std::uint32_t seed) : rng(seed) {}

Game::Game(const GameKnowlege& observation, const std::array<CardStack, 4>& hands) : rng(0) {
    const auto& history = observation.get_history();
    const auto round = std::find_if(history.rbegin(), history.rend(), [](const GameEvent& event) {
        return std::holds_alternative<RoundStarted>(event);
    });
    if (round == history.rend() || observation.get_turn() != 0 ||
        std::holds_alternative<RoundScored>(history.back())) {
        throw std::invalid_argument("A rollout must start during the observer's turn");
    }
    for (auto event = std::prev(round.base()); event != history.end(); ++event)
        publish_event(*event);
    for (PlayerID seat = 0; seat < 4; ++seat) {
        gameKnowledge.reveal_hand(seat, hands[seat]);
        players[seat].reveal_hand(hands[seat]);
    }
    if (gameKnowledge.get_cards_in_Location(Unkown))
        throw std::invalid_argument("A rollout must account for every card");
}

void Game::replay_decisions(const GameKnowlege& observation, const std::array<CardStack, 4>& hands,
                            const DecisionVisitor& visit) {
    const auto& history = observation.get_history();
    const auto round = std::find_if(history.rbegin(), history.rend(), [](const GameEvent& event) {
        return std::holds_alternative<RoundStarted>(event);
    });
    if (round == history.rend()) return;
    const auto begin = std::prev(round.base());
    // Turns start only after the exchange, so the round's first turn change opens play.
    const auto play = std::find_if(begin, history.end(), [](const GameEvent& event) {
        return std::holds_alternative<TurnChanged>(event);
    });
    if (play == history.end()) return;
    auto opening = hands;
    for (auto event = std::next(play); event != history.end(); ++event) {
        const auto* moved = std::get_if<CardsMoved>(&*event);
        if (moved && is_card_play(moved->reason)) opening[moved->player] |= moved->move.cards & CARD_BITS_MASK;
    }
    Game game;
    for (auto event = begin; event != std::next(play); ++event) game.publish_event(*event);
    for (PlayerID seat = 0; seat < 4; ++seat) {
        game.gameKnowledge.reveal_hand(seat, opening[seat]);
        game.players[seat].reveal_hand(opening[seat]);
    }
    for (auto event = std::next(play); event != history.end(); ++event) {
        PlayerID seat = 0;
        auto window = MoveOpportunity::Turn;
        MoveInfo made{};
        if (const auto* moved = std::get_if<CardsMoved>(&*event); moved && is_card_play(moved->reason)) {
            seat = moved->player;
            if (moved->reason == CardMoveReason::Bomb) window = MoveOpportunity::Bomb;
            made = moved->move;
        } else if (const auto* pass = std::get_if<Passed>(&*event)) {
            seat = pass->player;
        }
        if (seat != 0) {
            const auto& player = game.players[seat];
            visit(seat, player.get_knowledge(), player.hand, window, made);
        }
        game.publish_event(*event);
    }
}

void Game::set_controller(PlayerID seat, PlayerController* controller) {
    players.at(static_cast<std::size_t>(seat)).set_controller(controller);
}

void Game::set_move_policy(PlayerID seat, MovePolicy* policy) {
    players.at(static_cast<std::size_t>(seat)).set_move_policy(policy);
}

const GameKnowlege& Game::get_knowledge() const { return gameKnowledge; }

const GameKnowlege& Game::get_player_knowledge(PlayerID player) const {
    return players.at(static_cast<std::size_t>(player)).get_knowledge();
}

void Game::publish_event(const GameEvent& event) {
    gameKnowledge.apply_event(event);
    for (PlayerID id = 0; id < 4; ++id) players[id].receive_event(event_for_player(event, id));
}

void Game::check_peyman(PlayerID player, CallWindow window) {
    if (players[player].announce_peyman(window)) publish_event(PeymanCalled{player});
}

PlayerID Game::determine_starting_player() const {
    const Locations location = gameKnowledge.get_card_locations()[static_cast<int>(Cards::Mahjong)];
    if (location >= Locations::P0Hand && location <= Locations::P3Hand) {
        return static_cast<PlayerID>(location);
    }
    throw std::runtime_error("Could not find the wishing tree in any player's hand.");
}

PlayerID Game::determine_next_player(PlayerID current_player) const { return (current_player + 1) % 4; }

PlayerID Game::determine_next_active_player(PlayerID current_player) const {
    const auto counts = gameKnowledge.get_cards_in_hands();
    PlayerID next = determine_next_player(current_player);
    while (counts[next] == 0) next = determine_next_player(next);
    return next;
}

PlayerID Game::determine_next_player_after_dog(PlayerID current_player) const {
    const auto counts = gameKnowledge.get_cards_in_hands();
    PlayerID next = (current_player + 2) % 4;
    while (counts[next] == 0) next = determine_next_player(next);
    return next;
}

bool Game::round_ongoing() const {
    const auto counts = gameKnowledge.get_cards_in_hands();
    return (counts[0] != 0 || counts[2] != 0) && (counts[1] != 0 || counts[3] != 0);
}

PlayerID Game::determine_last() const {
    const auto counts = gameKnowledge.get_cards_in_hands();
    for (PlayerID id = 0; id < 4; ++id) {
        if (counts[id] != 0) return id;
    }
    return -1;
}

Standings Game::play_to(int limit) {
    Standings standings = gameKnowledge.get_standings();
    while ((standings[0] < limit && standings[1] < limit) || standings[0] == standings[1]) {
        play_round();
        standings = gameKnowledge.get_standings();
    }
    return standings;
}

template<bool with_log>
void Game::play_game(int limit) {
    const auto start_time = std::chrono::steady_clock::now();
    const auto first_event = gameKnowledge.get_history().size();
    const Standings standings = play_to(limit);
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start_time).count();
    if constexpr (with_log) gameKnowledge.print_history(first_event);
    if (standings[0] > standings[1]) {
        std::cout << "Team 1 wins with " << standings[0] << ":" << standings[1] << " points!\n";
    }
    else {
        std::cout << "Team 2 wins with " << standings[1] << ":" << standings[0] << " points!\n";
    }
    std::cout << "Game duration: " << elapsed << " ms\n";
}

void Game::apply_move(PlayerID player, const MoveInfo& move, bool interrupting) {
    MoveInfo played = move;
    if (move.type == MoveType::Single && (move.cards & cardBit(Cards::Phoenix))) {
        const MoveInfo& table = gameKnowledge.get_table_face();
        played.beat_value = table.length == 0 ? Beat_Value::Mahjong : table.beat_value;
        played.cards = (move.cards & CARD_BITS_MASK) | (static_cast<CardStack>(played.beat_value) << 60);
    }
    const Locations location = (move.cards & cardBit(Cards::Dog))
        ? static_cast<Locations>(Locations::P0Bank + player) : Locations::Table;
    publish_event(CardsMoved{static_cast<Locations>(Locations::P0Hand + player), location,
        played, popcount(played.cards & CARD_BITS_MASK),
        interrupting ? CardMoveReason::Bomb : CardMoveReason::Play, player});
    if (played.cards & cardBit(Cards::Mahjong)) {
        if (const auto wish = players[player].choose_wish()) publish_event(WishChosen{player, *wish});
    }
}

void Game::collect_table() {
    const CardStack cards = gameKnowledge.get_cards_in_Location(Locations::Table);
    if (cards == 0) return;
    const PlayerID winner = gameKnowledge.get_last_player();
    PlayerID recipient = winner;
    if (gameKnowledge.get_table_face().cards & cardBit(Cards::Dragon)) {
        recipient = players[winner].where_give_dragon_stack();
    }
    publish_event(CardsMoved{Locations::Table, static_cast<Locations>(Locations::P0Bank + recipient),
        {cards}, popcount(cards), CardMoveReason::TrickCollection, winner});
}

void Game::play_round() {
    publish_event(RoundStarted{gameKnowledge.get_standings()});
    std::array<Cards, static_cast<std::size_t>(Cards::Count)> deck;
    for (std::size_t index = 0; index < deck.size(); ++index) deck[index] = static_cast<Cards>(index);
    std::shuffle(deck.begin(), deck.end(), rng);
    std::size_t next_card = 0;
    const auto draw = [&](std::size_t count) {
        CardStack cards = 0;
        for (std::size_t index = 0; index < count; ++index) cards |= cardBit(deck[next_card++]);
        return cards;
    };
    for (PlayerID id = 0; id < 4; ++id) {
        give_cards_to_player(id, draw(8));
        if (players[id].announce_grand_peyman()) publish_event(GrandPeymanCalled{id});
    }
    for (PlayerID id = 0; id < 4; ++id) {
        give_cards_to_player(id, draw(6));
        check_peyman(id, CallWindow::BeforeExchange);
    }

    // All selections happen before anyone receives the exchanged cards.
    std::array<std::array<CardStack, 3>, 4> changes;
    for (PlayerID id = 0; id < 4; ++id) changes[id] = players[id].announce_change();
    for (PlayerID from = 0; from < 4; ++from) {
        for (int to = 0; to < 3; ++to) {
            const PlayerID target = (from + 3 - to) % 4;
            publish_event(CardsMoved{static_cast<Locations>(Locations::P0Hand + from),
                static_cast<Locations>(Locations::P0Hand + target), {changes[from][to]}, 1,
                CardMoveReason::Exchange, from});
        }
    }

    publish_event(TurnChanged{determine_starting_player()});
    play_remaining_round();
}

void Game::play_remaining_round() {
    if (gameKnowledge.get_turn() < 0 || !round_ongoing() ||
        std::holds_alternative<RoundScored>(gameKnowledge.get_history().back())) {
        throw std::logic_error("There is no active round to continue");
    }
    while (round_ongoing()) {
        PlayerID current = gameKnowledge.get_turn();
        const MoveInfo move = players[current].announce_move_to_table();
        check_peyman(current);
        if (move.cards != 0) {
            apply_move(current, move);
            if (!round_ongoing()) break;
            if (move.cards & cardBit(Cards::Dog)) {
                publish_event(TurnChanged{determine_next_player_after_dog(current)});
                continue;
            }
        }
        else {
            publish_event(Passed{current});
        }

        // Declined bomb opportunities do not become history entries.
        PlayerID candidate = determine_next_player(current);
        int checked = 0;
        while (checked < 4 && round_ongoing() && gameKnowledge.get_table_face().length != 0) {
            const MoveInfo bomb = players[candidate].announce_bomb();
            check_peyman(candidate);
            if (bomb.cards != 0) {
                apply_move(candidate, bomb, true);
                current = candidate;
                checked = 0;
            }
            else {
                ++checked;
            }
            candidate = determine_next_player(candidate);
        }
        if (!round_ongoing()) break;

        const PlayerID winner = gameKnowledge.get_last_player();
        const auto counts = gameKnowledge.get_cards_in_hands();
        int required_passes = 0;
        for (PlayerID id = 0; id < 4; ++id) {
            if (id != winner && counts[id] != 0) ++required_passes;
        }
        if (gameKnowledge.get_consecutive_passes() >= required_passes) {
            collect_table();
            const PlayerID leader = counts[winner] != 0 ? winner : determine_next_active_player(winner);
            publish_event(TurnChanged{leader});
        }
        else {
            publish_event(TurnChanged{determine_next_active_player(current)});
        }
    }
    if (!gameKnowledge.is_double_win()) collect_table();
    finish_round();
}

void Game::give_cards_to_player(PlayerID id, CardStack cards) {
    publish_event(CardsMoved{Locations::Unkown, static_cast<Locations>(Locations::P0Hand + id),
        {cards}, popcount(cards), CardMoveReason::Deal, id});
}

void Game::finish_round() {
    const PlayerID first_winner = gameKnowledge.get_first_finisher();
    Standings round_points = gameKnowledge.get_declaration_points();
    if (gameKnowledge.is_double_win()) {
        round_points[first_winner % 2] += 200;
    }
    else {
        const PlayerID last_player = determine_last();
        for (PlayerID id = 0; id < 4; ++id) {
            const int bank_points = gameKnowledge.get_points_in_Location(static_cast<Locations>(Locations::P0Bank + id));
            if (id == last_player) {
                round_points[(id + 1) % 2] += gameKnowledge.get_points_in_Location(static_cast<Locations>(Locations::P0Hand + id));
                round_points[first_winner % 2] += bank_points;
            }
            else {
                round_points[id % 2] += bank_points;
            }
        }
    }

    publish_event(RoundScored{round_points});
}

template void Game::play_game<false>(int);
template void Game::play_game<true>(int);

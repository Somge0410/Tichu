#pragma once

#include "game_event.h"

#include <array>
#include <cstddef>
#include <optional>
#include <random>
#include <vector>

class GameKnowlege {
public:
    GameKnowlege();
    void clear();
    void apply_event(const GameEvent& event);
    const std::vector<GameEvent>& get_history() const;
    void print_history(std::size_t first_event = 0) const;

    CardStack random_unkown_cards(std::size_t count, std::mt19937& rng) const;
    Standings get_standings() const;
    GrandPeyman get_grand_peyman() const;
    Peyman get_peyman() const;
    CardLocations get_card_locations() const;
    PlayerID get_turn() const;
    PlayerID get_last_player() const;
    std::array<int, 4> get_cards_in_hands() const;
    std::optional<CardType> get_wish() const;
    CardStack get_cards_in_Location(Locations location) const;
    PlayerID get_first_finisher() const;
    bool is_double_win() const;
    Standings get_declaration_points() const;
    int get_points_in_Location(Locations location) const;
    const MoveInfo& get_table_face() const;
    int get_consecutive_passes() const;

private:
    friend class Game;
    friend class Player;
    void reveal_hand(PlayerID seat, CardStack cards);
    void reset_round();
    void update_state(const GameEvent& event);
    void apply_card_move(const CardsMoved& event);

    CardLocations cardLocations = {};
    Standings standings = {0, 0};
    Points points = {};
    Peyman peyman = {};
    GrandPeyman grandPeyman = {};
    PlayerID turn = -1;
    PlayerID player_who_played_cards_on_table = -1;
    std::array<int, 4> cards_in_hands = {};
    std::optional<CardType> wish;
    PlayerID first_finisher = -1;
    MoveInfo table_face;
    int consecutive_passes = 0;
    std::vector<GameEvent> history;
};

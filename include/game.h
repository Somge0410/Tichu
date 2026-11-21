#pragma once

#include "game_state.h"
#include "player.h"

#include <array>
#include <cstddef>
#include <random>

class Game {
public:
    Game() = default;
    explicit Game(std::uint32_t seed);
    const GameKnowlege& get_knowledge() const;
    const GameKnowlege& get_player_knowledge(PlayerID player) const;
    template<bool with_log> void play_game(int limit);

private:
    void play_round();
    void publish_event(const GameEvent& event);
    void apply_move(PlayerID player, const MoveInfo& move, bool interrupting = false);
    void collect_table();
    void check_tichu(PlayerID player);
    void give_cards_to_player(PlayerID id, CardStack cards);
    void finish_round();

    std::array<Player, 4> players = {Player(0), Player(1), Player(2), Player(3)};
    GameKnowlege gameKnowledge;
    std::mt19937 rng{std::random_device{}()};
    PlayerID determine_starting_player() const;
    PlayerID determine_next_player(PlayerID current_player) const;
    PlayerID determine_next_active_player(PlayerID current_player) const;
    PlayerID determine_next_player_after_dog(PlayerID current_player) const;
    bool round_ongoing() const;
    PlayerID determine_last() const;
};

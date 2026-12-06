#pragma once

#include "game_state.h"
#include "player.h"

#include <array>
#include <cstddef>
#include <functional>
#include <random>

class Game {
public:
    Game() = default;
    explicit Game(std::uint32_t seed);
    // Reconstructs a round on the observer's turn using one possible allocation of the remaining cards.
    Game(const GameKnowlege& observation, const std::array<CardStack, 4>& hands);
    using DecisionVisitor = std::function<void(PlayerID seat, const GameKnowlege& view, CardStack hand,
                                               MoveOpportunity window, const MoveInfo& made)>;
    // Replays the observer's current round from its first play, with one possible allocation of the
    // current hands plus the cards each seat has played since. Before every play, pass or bomb another
    // seat made, visit sees that seat's own knowledge and hand at that moment. Seats do not learn the
    // hidden part of the exchange, which the observer never saw either.
    static void replay_decisions(const GameKnowlege& observation, const std::array<CardStack, 4>& hands,
                                 const DecisionVisitor& visit);
    // The caller owns the controller. A null pointer restores the built-in bot.
    void set_controller(PlayerID seat, PlayerController* controller);
    // Overrides just plays, passes and bomb decisions. Ownership stays with the caller.
    void set_move_policy(PlayerID seat, MovePolicy* policy);
    void play_round();
    void play_remaining_round();
    Standings play_to(int limit);
    const GameKnowlege& get_knowledge() const;
    const GameKnowlege& get_player_knowledge(PlayerID player) const;
    template<bool with_log> void play_game(int limit);

private:
    void publish_event(const GameEvent& event);
    void apply_move(PlayerID player, const MoveInfo& move, bool interrupting = false);
    void collect_table();
    void check_peyman(PlayerID player, CallWindow window = CallWindow::BeforeAction);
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

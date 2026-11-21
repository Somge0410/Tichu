#pragma once

#include "game_state.h"

#include <array>
#include <vector>

class Player {
public:
    explicit Player(PlayerID id);
    // Receives an event already filtered and expressed in player-relative seats.
    void receive_event(const GameEvent& event);
    const GameKnowlege& get_knowledge() const;

    MoveInfo announce_move_to_table();
    MoveInfo announce_bomb();
    CardType announce_wish() const;
    bool can_announce_tichu() const;
    bool can_announce_grand_tichu() const;
    std::array<CardStack, 3> announce_change() const;
    bool announce_tichu() const;
    bool announce_grand_tichu() const;
    bool has_cards_in_hand() const;
    int how_many_cards_in_hand() const;
    bool has_cards_left() const;
    PlayerID where_give_dragon_stack() const;

private:
    PlayerID id = 0;
    GameKnowlege gameKnowlege;
    CardStack hand = 0;
    void remove_cards_from_hand(CardStack stack);
    void add_cards_to_hand(CardStack stack);
    void ensure_moves_generated();
    int hand_strength() const;
    bool moves_already_generated = false;
    bool has_played = false;
    std::vector<MoveInfo> generated_moves;
};

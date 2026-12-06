#pragma once

#include "player_controller.h"

#include <array>
#include <vector>

// The moves a seat may choose from its generated moves: plays that beat the table, the wished rank when it
// is forced, only bombs during an interrupt, and a pass whenever a pass is allowed. Empty when the seat
// has no decision to make.
std::vector<MoveInfo> legal_moves(const std::vector<MoveInfo>& generated, CardStack hand, const GameKnowlege& view,
                                  MoveOpportunity window);

class Player {
public:
    explicit Player(PlayerID id);
    void set_controller(PlayerController* controller);
    void set_move_policy(MovePolicy* policy);
    // Receives an event already filtered and expressed in player-relative seats.
    void receive_event(const GameEvent& event);
    const GameKnowlege& get_knowledge() const;

    MoveInfo announce_move_to_table();
    MoveInfo announce_bomb();
    CardType announce_wish() const;
    std::optional<CardType> choose_wish() const;
    bool can_announce_peyman() const;
    bool can_announce_grand_peyman() const;
    std::array<CardStack, 3> announce_change() const;
    bool announce_peyman(CallWindow window = CallWindow::BeforeAction) const;
    bool announce_grand_peyman() const;
    bool has_cards_in_hand() const;
    int how_many_cards_in_hand() const;
    bool has_cards_left() const;
    PlayerID where_give_dragon_stack() const;

private:
    friend class Game;
    void reveal_hand(CardStack cards);
    PlayerID id = 0;
    PlayerController* controller = nullptr;
    MovePolicy* move_policy = nullptr;
    GameKnowlege gameKnowlege;
    CardStack hand = 0;
    void remove_cards_from_hand(CardStack stack);
    void add_cards_to_hand(CardStack stack);
    void ensure_moves_generated();
    MoveInfo choose_move(MoveOpportunity window);
    bool moves_already_generated = false;
    bool has_played = false;
    std::vector<MoveInfo> generated_moves;
};

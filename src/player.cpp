#include "player.h"

#include "cards.h"
#include "move_generation.h"

#include <algorithm>
#include <stdexcept>

Player::Player(PlayerID id) : id(id) {
    if (id < 0 || id >= 4) throw std::out_of_range("Invalid player");
}

const GameKnowlege& Player::get_knowledge() const {
    return gameKnowlege;
}

void Player::receive_event(const GameEvent& event) {
    gameKnowlege.apply_event(event);
    if (std::holds_alternative<RoundStarted>(event)) {
        hand = 0;
        generated_moves.clear();
        moves_already_generated = false;
        has_played = false;
    }
    else if (const auto* moved = std::get_if<CardsMoved>(&event)) {
        if (moved->from == Locations::P0Hand) {
            remove_cards_from_hand(moved->move.cards);
            if (is_card_play(moved->reason)) has_played = true;
        }
        if (moved->to == Locations::P0Hand) add_cards_to_hand(moved->move.cards);
    }
}

MoveInfo Player::announce_move_to_table() {
    if (hand == 0) return {};
    ensure_moves_generated();
    const MoveInfo& table_move = gameKnowlege.get_table_face();
    const auto wish = gameKnowlege.get_wish();
    // Phoenix may complete the combination, but cannot replace the wished card.
    const bool must_fulfill_wish = wish && std::any_of(generated_moves.begin(), generated_moves.end(),
        [&](const MoveInfo& move) { return beats(move, table_move) && contains_rank(move.cards, *wish); });
    for (auto it = generated_moves.rbegin(); it != generated_moves.rend(); ++it) {
        if (beats(*it, table_move) && (!must_fulfill_wish || contains_rank(it->cards, *wish))) return *it;
    }
    return {};
}

MoveInfo Player::announce_bomb() {
    if (hand == 0 || gameKnowlege.get_table_face().length == 0) return {};
    ensure_moves_generated();
    for (auto it = generated_moves.rbegin(); it != generated_moves.rend(); ++it) {
        if (it->type == MoveType::Bomb && beats(*it, gameKnowlege.get_table_face())) return *it;
    }
    return {};
}

CardType Player::announce_wish() const { return CardType::Two; }

bool Player::can_announce_tichu() const {
    return hand != 0 && !has_played && !gameKnowlege.get_tichu()[0] && !gameKnowlege.get_grand_tichu()[0];
}

bool Player::can_announce_grand_tichu() const {
    return can_announce_tichu() && popcount(hand) <= 8;
}

std::array<CardStack, 3> Player::announce_change() const {
    CardStack hand_copy = hand;
    std::array<CardStack, 3> change = {};
    for (int i = 0; i < 3; ++i) {
        const int card = pop_lsb(hand_copy);
        if (card < 0 || card >= static_cast<int>(Cards::Count)) {
            throw std::logic_error("Player does not have three valid cards to exchange.");
        }
        change[i] = CardStack{1} << card;
    }
    return change;
}

bool Player::announce_tichu() const {
    return can_announce_tichu() && !gameKnowlege.get_tichu()[2] &&
        !gameKnowlege.get_grand_tichu()[2] && hand_strength() >= 5;
}

bool Player::announce_grand_tichu() const {
    return can_announce_grand_tichu() && !gameKnowlege.get_grand_tichu()[2] && hand_strength() >= 4;
}

bool Player::has_cards_in_hand() const { return hand != 0; }
int Player::how_many_cards_in_hand() const { return popcount(hand); }
bool Player::has_cards_left() const { return has_cards_in_hand(); }
PlayerID Player::where_give_dragon_stack() const { return (id + 1) % 4; }

void Player::remove_cards_from_hand(CardStack stack) {
    const CardStack cards = stack & CARD_BITS_MASK;
    hand &= ~cards;
    generated_moves.erase(std::remove_if(generated_moves.begin(), generated_moves.end(),
        [cards](const MoveInfo& move) { return (move.cards & cards) != 0; }), generated_moves.end());
}

void Player::add_cards_to_hand(CardStack stack) {
    hand |= stack & CARD_BITS_MASK;
    moves_already_generated = false;
}

void Player::ensure_moves_generated() {
    if (!moves_already_generated) {
        generated_moves = generate_moves(hand);
        moves_already_generated = true;
    }
}

int Player::hand_strength() const {
    int strength = popcount(hand & (CardStack{0xF} << static_cast<int>(Cards::BlueAce)));
    strength += (hand & cardBit(Cards::Dragon)) ? 2 : 0;
    strength += (hand & cardBit(Cards::Phoenix)) ? 1 : 0;
    for (int rank = 2; rank <= 14; ++rank) {
        const CardStack mask = CardStack{0xF} << (3 + 4 * (rank - 2));
        if ((hand & mask) == mask) strength += 2;
    }
    return strength;
}

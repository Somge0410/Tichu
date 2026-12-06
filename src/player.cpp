#include "player.h"

#include "cards.h"
#include "move_generation.h"

#include <algorithm>
#include <stdexcept>

Player::Player(PlayerID id) : id(id) {
    if (id < 0 || id >= 4) throw std::out_of_range("Invalid player");
}

void Player::set_controller(PlayerController* value) { controller = value; }
void Player::set_move_policy(MovePolicy* value) { move_policy = value; }

const GameKnowlege& Player::get_knowledge() const {
    return gameKnowlege;
}

void Player::reveal_hand(CardStack cards) {
    gameKnowlege.reveal_hand(0, cards);
    add_cards_to_hand(cards);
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
    if (controller) controller->on_event(gameKnowlege, event);
}

MoveInfo Player::announce_move_to_table() { return choose_move(MoveOpportunity::Turn); }
MoveInfo Player::announce_bomb() { return choose_move(MoveOpportunity::Bomb); }

namespace {
struct MoveRule {
    bool interrupt, forced;
    std::optional<CardType> wish;
    MoveInfo table;
    bool allowed(const MoveInfo& move) const {
        return (!interrupt || move.type == MoveType::Bomb) && beats(move, table) &&
            (!forced || contains_rank(move.cards, *wish));
    }
};

MoveRule move_rule(const std::vector<MoveInfo>& generated, const GameKnowlege& view, MoveOpportunity window) {
    const bool interrupt = window == MoveOpportunity::Bomb;
    const auto& table = view.get_table_face();
    const auto wish = view.get_wish();
    const bool forced = !interrupt && wish && std::any_of(generated.begin(), generated.end(),
        [&](const MoveInfo& move) { return beats(move, table) && contains_rank(move.cards, *wish); });
    return {interrupt, forced, wish, table};
}
} // namespace

std::vector<MoveInfo> legal_moves(const std::vector<MoveInfo>& generated, CardStack hand, const GameKnowlege& view,
                                  MoveOpportunity window) {
    const auto& table = view.get_table_face();
    if (hand == 0 || (window == MoveOpportunity::Bomb && table.length == 0)) return {};
    const auto rule = move_rule(generated, view, window);
    std::vector<MoveInfo> legal;
    for (const auto& move : generated) {
        if (rule.allowed(move)) legal.push_back(move);
    }
    if (rule.interrupt && legal.empty()) return {};
    if (table.length != 0 && !rule.forced) legal.emplace_back();
    return legal;
}

MoveInfo Player::choose_move(MoveOpportunity window) {
    const auto& table = gameKnowlege.get_table_face();
    if (hand == 0 || (window == MoveOpportunity::Bomb && table.length == 0)) return {};
    ensure_moves_generated();
    MovePolicy* policy = move_policy ? move_policy : controller;
    if (!policy) {
        const auto rule = move_rule(generated_moves, gameKnowlege, window);
        const auto best = std::find_if(generated_moves.rbegin(), generated_moves.rend(),
                                       [&](const MoveInfo& move) { return rule.allowed(move); });
        return best == generated_moves.rend() ? MoveInfo{} : *best;
    }
    const auto legal = legal_moves(generated_moves, hand, gameKnowlege, window);
    if (legal.empty()) return {};
    return legal.at(policy->choose_move(gameKnowlege, legal, window, can_announce_peyman()));
}

CardType Player::announce_wish() const { return choose_wish().value_or(CardType::Two); }

std::optional<CardType> Player::choose_wish() const {
    if (!controller) return CardType::Two;
    const auto rank = controller->choose_wish(gameKnowlege);
    if (rank && (*rank < CardType::Two || *rank > CardType::Ace)) throw std::out_of_range("Invalid wish");
    return rank;
}

bool Player::can_announce_peyman() const {
    return hand != 0 && !has_played && !gameKnowlege.get_peyman()[0] && !gameKnowlege.get_grand_peyman()[0];
}

bool Player::can_announce_grand_peyman() const {
    return can_announce_peyman() && popcount(hand) <= 8;
}

std::array<CardStack, 3> Player::announce_change() const {
    CardStack hand_copy = hand;
    if (controller) {
        const auto change = controller->choose_exchange(gameKnowlege);
        for (const auto card : change) {
            if (popcount(card) != 1 || !(card & hand_copy)) throw std::invalid_argument("Invalid exchange card");
            hand_copy ^= card;
        }
        return change;
    }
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

bool Player::announce_peyman(CallWindow window) const {
    if (!can_announce_peyman()) return false;
    if (controller) return controller->call_peyman(gameKnowlege, window);
    return !gameKnowlege.get_peyman()[2] &&
        !gameKnowlege.get_grand_peyman()[2] && declaration_strength(hand) >= 5;
}

bool Player::announce_grand_peyman() const {
    if (!can_announce_grand_peyman()) return false;
    if (controller) return controller->call_peyman(gameKnowlege, CallWindow::FirstEight);
    return !gameKnowlege.get_grand_peyman()[2] && declaration_strength(hand) >= 4;
}

bool Player::has_cards_in_hand() const { return hand != 0; }
int Player::how_many_cards_in_hand() const { return popcount(hand); }
bool Player::has_cards_left() const { return has_cards_in_hand(); }
PlayerID Player::where_give_dragon_stack() const {
    const PlayerID relative = controller ? controller->choose_dragon_recipient(gameKnowlege) : 1;
    if (relative != 1 && relative != 3) throw std::invalid_argument("The trick must be given to an opponent");
    return (id + relative) % 4;
}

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

#include "game_state.h"

#include "cards.h"

#include <algorithm>
#include <stdexcept>
#include <type_traits>

namespace {
bool is_hand(Locations location) {
    return location >= Locations::P0Hand && location <= Locations::P3Hand;
}

void require_player(PlayerID player) {
    if (player < 0 || player >= 4) throw std::out_of_range("Invalid player in event");
}
}

GameKnowlege::GameKnowlege() {
    clear();
}

void GameKnowlege::clear() {
    reset_round();
    standings = {0, 0};
    history.clear();
}

void GameKnowlege::reset_round() {
    cardLocations.fill(Locations::Unkown);
    points.fill(0);
    peyman.fill(false);
    grandPeyman.fill(false);
    cards_in_hands.fill(0);
    wish.reset();
    first_finisher = -1;
    turn = -1;
    player_who_played_cards_on_table = -1;
    table_face = {};
    consecutive_passes = 0;
}

void GameKnowlege::reveal_hand(PlayerID seat, CardStack cards) {
    const auto location = static_cast<Locations>(P0Hand + seat);
    if ((cards & ~CARD_BITS_MASK) || popcount(cards) != cards_in_hands[seat] ||
        (get_cards_in_Location(location) & ~cards)) {
        throw std::invalid_argument("Sampled hand disagrees with the observed hand");
    }
    while (cards) {
        const int card = pop_lsb(cards);
        if (cardLocations[card] == location) continue;
        if (cardLocations[card] != Unkown)
            throw std::invalid_argument("Sampled card already has a location");
        cardLocations[card] = location;
        points[location] += get_Points(static_cast<Cards>(card));
    }
}

void GameKnowlege::apply_card_move(const CardsMoved& event) {
    const int from = static_cast<int>(event.from);
    const int to = static_cast<int>(event.to);
    const CardStack cards = event.move.cards & CARD_BITS_MASK;
    const int visible_count = popcount(cards);
    const bool private_transfer = event.reason == CardMoveReason::Deal ||
        event.reason == CardMoveReason::Exchange;
    if (from < 0 || from > Locations::Unkown || to < 0 || to > Locations::Unkown ||
        event.from == event.to || event.count <= 0 || event.count > 56 ||
        (visible_count != event.count && !(private_transfer && visible_count == 0))) {
        throw std::invalid_argument("Invalid card transfer");
    }
    if (is_hand(event.from) && cards_in_hands[from] < event.count) {
        throw std::invalid_argument("Card transfer exceeds the source hand");
    }
    if (is_card_play(event.reason)) {
        require_player(event.player);
        if (!is_hand(event.from) || from != event.player ||
            (event.to != Locations::Table &&
                !(cards == cardBit(Cards::Dog) && to == Locations::P0Bank + event.player))) {
            throw std::invalid_argument("Invalid source or destination for a play");
        }
    }

    CardStack remaining = cards;
    while (remaining) {
        const int card = pop_lsb(remaining);
        if (cardLocations[card] != Locations::Unkown && cardLocations[card] != event.from) {
            throw std::invalid_argument("Card is not in the transfer source");
        }
    }
    if (is_hand(event.from)) cards_in_hands[from] -= event.count;
    if (is_hand(event.to)) cards_in_hands[to] += event.count;
    remaining = cards;
    while (remaining) {
        const int card = pop_lsb(remaining);
        const int card_points = get_Points(static_cast<Cards>(card));
        const Locations previous = cardLocations[card];
        if (previous != Locations::Unkown) points[static_cast<int>(previous)] -= card_points;
        cardLocations[card] = event.to;
        points[to] += card_points;
    }

    if (is_card_play(event.reason)) {
        player_who_played_cards_on_table = event.player;
        table_face = event.to == Locations::Table ? event.move : MoveInfo{};
        consecutive_passes = 0;
        if (first_finisher == -1 && cards_in_hands[event.player] == 0) {
            first_finisher = event.player;
        }
        if (wish && contains_rank(cards, *wish)) wish.reset();
    }
    else if (event.reason == CardMoveReason::TrickCollection) {
        table_face = {};
        consecutive_passes = 0;
    }
}

void GameKnowlege::apply_event(const GameEvent& event) {
    update_state(event);
    history.push_back(event);
}

void GameKnowlege::update_state(const GameEvent& event) {
    std::visit([this](const auto& value) {
        using Event = std::decay_t<decltype(value)>;
        if constexpr (std::is_same_v<Event, CardsMoved>) {
            apply_card_move(value);
        }
        else if constexpr (std::is_same_v<Event, RoundStarted>) {
            reset_round();
            standings = value.standings;
        }
        else if constexpr (std::is_same_v<Event, RoundScored>) {
            for (int team = 0; team < 2; ++team) standings[team] += value.points[team];
            wish.reset();
        }
        else {
            require_player(value.player);
            if constexpr (std::is_same_v<Event, Passed>) {
                if (cards_in_hands[value.player] == 0 || table_face.length == 0 || turn != value.player) {
                    throw std::invalid_argument("Pass is not an ordinary player decision");
                }
                ++consecutive_passes;
            }
            else if constexpr (std::is_same_v<Event, PeymanCalled>) {
                if (peyman[value.player] || grandPeyman[value.player]) {
                    throw std::invalid_argument("Duplicate Peyman declaration");
                }
                peyman[value.player] = true;
            }
            else if constexpr (std::is_same_v<Event, GrandPeymanCalled>) {
                if (peyman[value.player] || grandPeyman[value.player]) {
                    throw std::invalid_argument("Duplicate Grand Peyman declaration");
                }
                grandPeyman[value.player] = true;
            }
            else if constexpr (std::is_same_v<Event, WishChosen>) {
                if (value.rank < CardType::Two || value.rank > CardType::Ace) {
                    throw std::invalid_argument("Invalid rank for a wish");
                }
                wish = value.rank;
            }
            else if constexpr (std::is_same_v<Event, TurnChanged>) {
                turn = value.player;
            }
        }
    }, event);
}

const std::vector<GameEvent>& GameKnowlege::get_history() const { return history; }

CardStack GameKnowlege::random_unkown_cards(std::size_t count, std::mt19937& rng) const {
    std::vector<int> unknown_cards;
    for (int i = 0; i < static_cast<int>(Cards::Count); ++i) {
        if (cardLocations[i] == Locations::Unkown) unknown_cards.push_back(i);
    }
    if (count > unknown_cards.size()) throw std::invalid_argument("Not enough unknown cards to select from.");
    std::shuffle(unknown_cards.begin(), unknown_cards.end(), rng);
    CardStack result = 0;
    for (std::size_t i = 0; i < count; ++i) result |= CardStack{1} << unknown_cards[i];
    return result;
}

Standings GameKnowlege::get_standings() const { return standings; }
GrandPeyman GameKnowlege::get_grand_peyman() const { return grandPeyman; }
Peyman GameKnowlege::get_peyman() const { return peyman; }
CardLocations GameKnowlege::get_card_locations() const { return cardLocations; }
PlayerID GameKnowlege::get_turn() const { return turn; }
PlayerID GameKnowlege::get_last_player() const { return player_who_played_cards_on_table; }
std::array<int, 4> GameKnowlege::get_cards_in_hands() const { return cards_in_hands; }
std::optional<CardType> GameKnowlege::get_wish() const { return wish; }
PlayerID GameKnowlege::get_first_finisher() const { return first_finisher; }

bool GameKnowlege::is_double_win() const {
    if (first_finisher < 0) return false;
    return cards_in_hands[(first_finisher + 2) % 4] == 0 &&
        cards_in_hands[(first_finisher + 1) % 4] != 0 &&
        cards_in_hands[(first_finisher + 3) % 4] != 0;
}

Standings GameKnowlege::get_declaration_points() const {
    Standings result = {};
    for (PlayerID id = 0; id < 4; ++id) {
        const int stake = (peyman[id] ? 100 : 0) + (grandPeyman[id] ? 200 : 0);
        result[id % 2] += id == first_finisher ? stake : -stake;
    }
    return result;
}

int GameKnowlege::get_points_in_Location(Locations location) const { return points.at(static_cast<std::size_t>(location)); }
const MoveInfo& GameKnowlege::get_table_face() const { return table_face; }
int GameKnowlege::get_consecutive_passes() const { return consecutive_passes; }

CardStack GameKnowlege::get_cards_in_Location(Locations location) const {
    CardStack result = 0;
    for (int i = 0; i < static_cast<int>(Cards::Count); ++i) {
        if (cardLocations[i] == location) result |= CardStack{1} << i;
    }
    return result;
}

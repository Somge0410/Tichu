#include "game.h"
#include "cards.h"
#include "move_generation.h"

#include <algorithm>
#include <iostream>
#include <random>
#include <regex>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

constexpr bool constant_bit_operations() {
    CardStack cards = (CardStack{1} << 63) | (CardStack{1} << 5);
    return popcount(cards) == 2 && lsb(cards) == 5 && pop_lsb(cards) == 5 &&
        pop_lsb(cards) == 63 && pop_lsb(cards) == -1 && cards == 0;
}
static_assert(constant_bit_operations(), "Bit operations must remain usable in constant expressions");
static_assert(lsb(CardStack{0}) == -1 && popcount(CardStack{0}) == 0, "Zero bit operations are incorrect");
static_assert(popcount(~CardStack{0}) == 64, "Population count must include all 64 bits");

void check_bit_operations() {
    const auto check = [](CardStack value) {
        int expected_count = 0;
        int expected_index = -1;
        for (int bit = 0; bit < 64; ++bit) {
            if (value & (CardStack{1} << bit)) {
                ++expected_count;
                if (expected_index == -1) expected_index = bit;
            }
        }
        require(popcount(value) == expected_count, "Fast population count is incorrect");
        require(card_bits::popcount_fallback(value) == expected_count, "Portable population count is incorrect");
        require(lsb(value) == expected_index, "Fast lowest-bit lookup is incorrect");
        CardStack remaining = value;
        require(pop_lsb(remaining) == expected_index, "Removing the lowest bit returned the wrong index");
        const CardStack expected_remaining = value == 0 ? 0 : value ^ (CardStack{1} << expected_index);
        require(remaining == expected_remaining, "Removing the lowest bit changed other bits");
    };
    check(0);
    check(~CardStack{0});
    for (int bit = 0; bit < 64; ++bit) check(CardStack{1} << bit);
    std::mt19937_64 random(12345);
    for (int sample = 0; sample < 2048; ++sample) check(random());
}

Player player_with(CardStack hand) {
    Player player(0);
    player.receive_event(RoundStarted{{0, 0}});
    player.receive_event(CardsMoved{Locations::Unkown, Locations::P0Hand, {hand},
        popcount(hand), CardMoveReason::Deal, 0});
    return player;
}

void put_on_table(Player& player, const MoveInfo& move) {
    const CardStack cards = move.cards & CARD_BITS_MASK;
    player.receive_event(CardsMoved{Locations::Unkown, Locations::P1Hand, {cards},
        popcount(cards), CardMoveReason::Deal, 1});
    player.receive_event(TurnChanged{1});
    player.receive_event(CardsMoved{Locations::P1Hand, Locations::Table, move,
        popcount(cards), CardMoveReason::Play, 1});
}

void wish_for(Player& player, CardType rank) {
    player.receive_event(WishChosen{1, rank});
}

void collect_table(Player& player) {
    const auto& knowledge = player.get_knowledge();
    const CardStack cards = knowledge.get_cards_in_Location(Locations::Table);
    const PlayerID winner = knowledge.get_last_player();
    const PlayerID recipient = (knowledge.get_table_face().cards & cardBit(Cards::Dragon))
        ? (winner + 1) % 4 : winner;
    player.receive_event(CardsMoved{Locations::Table, static_cast<Locations>(Locations::P0Bank + recipient),
        {cards}, popcount(cards), CardMoveReason::TrickCollection, winner});
}

void commit_move(Player& player, const MoveInfo& move, bool bomb = false) {
    const Locations target = (move.cards & cardBit(Cards::Dog)) ? Locations::P0Bank : Locations::Table;
    player.receive_event(CardsMoved{Locations::P0Hand, target, move, popcount(move.cards & CARD_BITS_MASK),
        bomb ? CardMoveReason::Bomb : CardMoveReason::Play, 0});
}

void check_phoenix() {
    const auto response = [](Cards card, Beat_Value base) {
        Player player = player_with(cardBit(card));
        put_on_table(player, {cardBit(Cards::Phoenix) | (static_cast<CardStack>(base) << 60),
            MoveType::Single, base, 1});
        return player.announce_move_to_table().cards;
    };
    require(response(Cards::Mahjong, Beat_Value::Mahjong) == 0, "Mahjong beat leading Phoenix");
    require(response(Cards::Blue2, Beat_Value::Mahjong) != 0, "Two failed to beat leading Phoenix");
    require(response(Cards::Blue8, Beat_Value::Eight) == 0, "Eight beat Phoenix over eight");
    require(response(Cards::Blue9, Beat_Value::Eight) != 0, "Nine failed to beat Phoenix over eight");
    require(response(Cards::BlueAce, Beat_Value::Ace) == 0, "Ace beat Phoenix over ace");
    require(response(Cards::Dragon, Beat_Value::Ace) != 0, "Dragon failed to beat Phoenix");

    std::ostringstream output;
    auto* previous = std::cout.rdbuf(output.rdbuf());
    print(MoveInfo{cardBit(Cards::Phoenix), MoveType::Single, Beat_Value::Mahjong, 1});
    print(MoveInfo{cardBit(Cards::Phoenix), MoveType::Single, Beat_Value::Eight, 1});
    print(MoveInfo{cardBit(Cards::Phoenix) | cardBit(Cards::BlueJack) |
        push_CardType_To_last_bits(Cards::BlueJack), MoveType::Pair, Beat_Value::Jack, 2});
    std::cout.rdbuf(previous);
    require(output.str().find("Simurgh=1.5") != std::string::npos, "Leading Simurgh log is wrong");
    require(output.str().find("Simurgh=8.5") != std::string::npos, "Simurgh response log is wrong");
    require(output.str().find("Simurgh=11") != std::string::npos, "Simurgh pair log is wrong");
}

void check_generators() {
    const CardStack triple = cardBit(Cards::Blue2) | cardBit(Cards::Green2) | cardBit(Cards::Black2);
    const auto triples = generate_moves(triple);
    require(std::any_of(triples.begin(), triples.end(), [&](const MoveInfo& move) {
        return move.type == MoveType::Triple && move.cards == triple;
    }), "Valid triple is missing");

    const CardStack straight = cardBit(Cards::Mahjong) | cardBit(Cards::Blue2) |
        cardBit(Cards::Green3) | cardBit(Cards::Red4) | cardBit(Cards::Black5);
    const auto straights = generate_moves(straight);
    require(std::any_of(straights.begin(), straights.end(), [&](const MoveInfo& move) {
        return move.type == MoveType::Straight && move.cards == straight;
    }), "Mahjong straight is missing");

    const CardStack four_twos = CardStack{0xF} << static_cast<int>(Cards::Blue2);
    const auto moves = generate_moves(four_twos | cardBit(Cards::Phoenix));
    require(std::none_of(moves.begin(), moves.end(), [](const MoveInfo& move) {
        return move.type == MoveType::FullHouse;
    }), "Five cards of the same rank formed a full house");
}

void check_wishes() {
    Player requester = player_with(cardBit(Cards::Mahjong) | cardBit(Cards::Blue2) | cardBit(Cards::BlueAce));
    require(requester.announce_wish() == CardType::Two, "Mahjong did not default to wishing for two");
    const MoveInfo mahjong = {cardBit(Cards::Mahjong), MoveType::Single, Beat_Value::Mahjong, 1};
    for (PlayerID id = 0; id < 4; ++id) {
        Player player(id);
        player.receive_event(event_for_player(CardsMoved{Locations::Unkown,
            static_cast<Locations>(Locations::P0Hand + id), {cardBit(Cards::Blue2) | cardBit(Cards::BlueAce)},
            2, CardMoveReason::Deal, id}, id));
        put_on_table(player, mahjong);
        wish_for(player, requester.announce_wish());
        require(player.announce_move_to_table().cards == cardBit(Cards::Blue2),
            "A player ignored the wished two in favor of a higher card");
    }

    Player required = player_with(cardBit(Cards::Blue8) | cardBit(Cards::BlueAce));
    put_on_table(required, {cardBit(Cards::Blue7), MoveType::Single, Beat_Value::Seven, 1});
    wish_for(required, CardType::Eight);
    require(required.announce_move_to_table().cards == cardBit(Cards::Blue8), "Wish was ignored");

    Player unavailable = player_with(cardBit(Cards::Blue8) | cardBit(Cards::BlueAce));
    put_on_table(unavailable, {cardBit(Cards::Blue9), MoveType::Single, Beat_Value::Nine, 1});
    wish_for(unavailable, CardType::Eight);
    require(unavailable.announce_move_to_table().cards == cardBit(Cards::BlueAce), "Unplayable wish blocked a legal move");

    const CardStack fours = CardStack{0xF} << static_cast<int>(Cards::Blue4);
    Player forced_bomb = player_with(fours | cardBit(Cards::Dragon));
    put_on_table(forced_bomb, {cardBit(Cards::BlueAce), MoveType::Single, Beat_Value::Ace, 1});
    wish_for(forced_bomb, CardType::Four);
    require(forced_bomb.announce_move_to_table().type == MoveType::Bomb, "Wish did not force a legal bomb");

    Player wildcard = player_with(cardBit(Cards::Phoenix) | cardBit(Cards::BlueAce));
    put_on_table(wildcard, {cardBit(Cards::Blue7), MoveType::Single, Beat_Value::Seven, 1});
    wish_for(wildcard, CardType::Eight);
    require(wildcard.announce_move_to_table().cards != 0, "Phoenix was wrongly treated as a natural wished card");

    Player waiting = player_with(cardBit(Cards::Blue2) | cardBit(Cards::BlueAce));
    put_on_table(waiting, {cardBit(Cards::Dragon), MoveType::Single, Beat_Value::Dragon, 1});
    wish_for(waiting, CardType::Two);
    require(waiting.announce_move_to_table().cards == 0, "Unplayable wish prevented passing");
    collect_table(waiting);
    require(waiting.announce_move_to_table().cards == cardBit(Cards::Blue2),
        "Wish did not carry over to the next trick's lead");

    Player released = player_with(cardBit(Cards::Blue2) | cardBit(Cards::BlueAce));
    put_on_table(released, mahjong);
    wish_for(released, CardType::Two);
    put_on_table(released, {cardBit(Cards::Green2), MoveType::Single, Beat_Value::Two, 1});
    collect_table(released);
    require(released.announce_move_to_table().cards == cardBit(Cards::BlueAce),
        "Fulfilled wish still restricted another player's move");

    const CardStack straight_cards = cardBit(Cards::Blue2) | cardBit(Cards::Green3) |
        cardBit(Cards::Red4) | cardBit(Cards::Black5) | cardBit(Cards::Phoenix);
    Player straight = player_with(straight_cards | cardBit(Cards::Blue7));
    put_on_table(straight, {cardBit(Cards::Mahjong) | cardBit(Cards::Green2) |
        cardBit(Cards::Red3) | cardBit(Cards::Black4) | cardBit(Cards::Green5),
        MoveType::Straight, Beat_Value::Mahjong, 5});
    wish_for(straight, CardType::Two);
    const MoveInfo straight_move = straight.announce_move_to_table();
    require(straight_move.type == MoveType::Straight && (straight_move.cards & CARD_BITS_MASK) == straight_cards,
        "Wish did not force a straight completed with Phoenix instead of a higher straight");

    const CardStack twos = CardStack{0xF} << static_cast<int>(Cards::Blue2);
    const CardStack threes = CardStack{0xF} << static_cast<int>(Cards::Blue3);
    Player bomb_choice = player_with(twos | threes);
    put_on_table(bomb_choice, {cardBit(Cards::BlueAce), MoveType::Single, Beat_Value::Ace, 1});
    wish_for(bomb_choice, CardType::Two);
    require(bomb_choice.announce_move_to_table().cards == twos,
        "Wish did not force the matching bomb instead of a stronger bomb");

    Player interrupting = player_with(twos | threes);
    put_on_table(interrupting, mahjong);
    wish_for(interrupting, CardType::Two);
    require(interrupting.announce_bomb().cards == threes,
        "Out-of-turn bomb was incorrectly required to fulfill the wish");
}

void check_wish_gameplay() {
    Game game(12345);
    std::ostringstream output;
    auto* previous = std::cout.rdbuf(output.rdbuf());
    try {
        game.play_game<true>(500);
    }
    catch (...) {
        std::cout.rdbuf(previous);
        throw;
    }
    std::cout.rdbuf(previous);

    const std::string log = output.str();
    const std::size_t requested = log.find(" wishes for rank 2.");
    require(requested != std::string::npos, "Playing Mahjong did not announce the default wish");
    require(log.find(" fulfills the wish for rank 2.", requested) != std::string::npos,
        "Mahjong wish was never fulfilled during actual gameplay");
    const std::size_t last_request = log.rfind(" wishes for rank 2.");
    const std::size_t last_fulfillment = log.rfind(" fulfills the wish for rank 2.");
    if (last_fulfillment > last_request) {
        require(!game.get_knowledge().get_wish(), "Fulfilled wish remained active in the game state");
    }
}

void check_bombs_and_declarations() {
    const CardStack fours = CardStack{0xF} << static_cast<int>(Cards::Blue4);
    Player bomber = player_with(fours);
    require(bomber.announce_bomb().cards == 0, "Bomb played onto an empty table");
    put_on_table(bomber, {cardBit(Cards::Dragon), MoveType::Single, Beat_Value::Dragon, 1});
    const MoveInfo bomb = bomber.announce_bomb();
    require(bomb.cards == fours, "Bomb failed to beat Dragon out of turn");
    require(bomber.how_many_cards_in_hand() == 4, "Selecting a bomb changed the hand before acceptance");
    require(bomber.announce_bomb().cards == fours, "Repeated bomb selection changed the decision");
    commit_move(bomber, bomb, true);
    require(!bomber.has_cards_in_hand(), "Accepted bomb was not removed from hand");
    require(!bomber.can_announce_peyman(), "Player could declare after bombing");

    const CardStack fives = CardStack{0xF} << static_cast<int>(Cards::Blue5);
    Player counter = player_with(fives);
    put_on_table(counter, {fours, MoveType::Bomb, Beat_Value::Four, 4});
    require(counter.announce_bomb().cards == fives, "Higher bomb failed to counter");

    const CardStack aces = CardStack{0xF} << static_cast<int>(Cards::BlueAce);
    Player strong = player_with(aces | cardBit(Cards::Dragon) | cardBit(Cards::Phoenix));
    require(strong.announce_grand_peyman(), "Strong eight-card-or-smaller hand never declares Grand Peyman");
    require(strong.announce_peyman(), "Strong hand never declares Peyman");
    strong.receive_event(GrandPeymanCalled{0});
    require(!strong.announce_peyman() && !strong.announce_grand_peyman(), "Duplicate declaration was allowed");

    Player played = player_with(cardBit(Cards::Blue2) | aces);
    const MoveInfo opening = played.announce_move_to_table();
    require(opening.cards != 0, "Opening move failed");
    require(played.can_announce_peyman(), "Selecting a move prematurely closed Peyman eligibility");
    commit_move(played, opening);
    require(!played.can_announce_peyman(), "Player could declare after their first play");
}

void check_dog_transfers() {
    GameKnowlege knowledge;
    knowledge.apply_event(RoundStarted{{0, 0}});
    knowledge.apply_event(CardsMoved{Locations::Unkown, Locations::P0Hand, {cardBit(Cards::Dog)},
        1, CardMoveReason::Deal, 0});
    knowledge.apply_event(CardsMoved{Locations::P0Hand, Locations::P1Hand, {cardBit(Cards::Dog)},
        1, CardMoveReason::Exchange, 0});
    require(knowledge.get_last_player() == -1, "Dealing or exchange unexpectedly changed last player");
    require(knowledge.get_cards_in_hands() == std::array<int, 4>{0, 1, 0, 0}, "Exchange hand counts are wrong");
    knowledge.apply_event(CardsMoved{Locations::P1Hand, Locations::P1Bank, {cardBit(Cards::Dog)},
        1, CardMoveReason::Play, 1});
    require(knowledge.get_cards_in_hands()[1] == 0, "Playing Dog did not update the hand count");
    require(knowledge.get_last_player() == 1 && knowledge.get_first_finisher() == 1,
        "Playing Dog did not update player information");
}

void check_dealing() {
    std::ostringstream output;
    auto* previous = std::cout.rdbuf(output.rdbuf());
    try {
        Game game(12345);
        game.play_game<true>(1);
    }
    catch (...) {
        std::cout.rdbuf(previous);
        throw;
    }
    std::cout.rdbuf(previous);

    const std::string log = output.str();
    const std::string header = "Giving  cards to ";
    const std::regex card_pattern(R"(\{\s*([^{}\r\n]+?)\s*\})");
    std::set<std::string> seen;
    std::array<int, 4> hand_sizes = {};
    std::size_t start = log.find(header);
    for (int deal = 0; deal < 8; ++deal) {
        require(start != std::string::npos, "A dealing stage is missing");
        const std::size_t line_end = log.find('\n', start);
        require(log.substr(start + header.size(), line_end - start - header.size()) ==
            "P" + std::to_string(deal % 4) + "Hand", "Dealing changed the player order");
        const std::size_t next = log.find(header, line_end);
        const std::string block = log.substr(line_end, next - line_end);
        int card_count = 0;
        for (std::sregex_iterator match(block.begin(), block.end(), card_pattern), end; match != end; ++match) {
            std::istringstream words((*match)[1].str());
            std::string word;
            std::string card;
            while (words >> word) {
                if (!card.empty()) card += ' ';
                card += word;
            }
            require(seen.insert(card).second, "The same card was dealt more than once");
            ++card_count;
        }
        require(card_count == (deal < 4 ? 8 : 6), "The eight-card/six-card dealing stages changed");
        hand_sizes[deal % 4] += card_count;
        start = next;
    }
    require(seen.size() == static_cast<std::size_t>(Cards::Count), "The deck was not dealt completely");
    for (int count : hand_sizes) require(count == 14, "A player did not receive fourteen cards");
}

void check_complete_games() {
    std::ostringstream output;
    auto* previous = std::cout.rdbuf(output.rdbuf());
    try {
        for (unsigned seed = 0; seed < 40; ++seed) {
            Game game(seed);
            game.play_game<false>(500);
            const GameKnowlege& knowledge = game.get_knowledge();
            const auto standings = knowledge.get_standings();
            require(std::max(standings[0], standings[1]) >= 500 && standings[0] != standings[1], "Game ended before the point limit");
            const auto counts = knowledge.get_cards_in_hands();
            const auto locations = knowledge.get_card_locations();
            for (int card = 0; card < static_cast<int>(Cards::Count); ++card) {
                require(locations[card] != Locations::Unkown, "A card was never dealt");
            }
            int points = 0;
            for (int id = 0; id < 4; ++id) {
                const auto hand = static_cast<Locations>(static_cast<int>(Locations::P0Hand) + id);
                require(counts[id] == popcount(knowledge.get_cards_in_Location(hand)), "Hand count diverged from card locations");
            }
            for (int location = 0; location <= static_cast<int>(Locations::P3Bank); ++location) {
                points += knowledge.get_points_in_Location(static_cast<Locations>(location));
            }
            require(points == 100, "Card points were lost or duplicated");
            const PlayerID first = knowledge.get_first_finisher();
            require(first >= 0 && first < 4 && counts[first] == 0, "First finisher was not recorded correctly");
        }
    }
    catch (...) {
        std::cout.rdbuf(previous);
        throw;
    }
    std::cout.rdbuf(previous);
}
}

int main() {
    try {
        check_bit_operations();
        check_phoenix();
        check_generators();
        check_wishes();
        check_wish_gameplay();
        check_bombs_and_declarations();
        check_dog_transfers();
        check_dealing();
        check_complete_games();
        std::cout << "All bit, dealing, rule checks and 40 seeded games passed.\n";
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

#include "game.h"
#include "cards.h"
#include "move_generation.h"

#include <algorithm>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace {
void require(bool value, const char* message) {
    if (!value)
        throw std::runtime_error(message);
}
bool same(const MoveInfo& a, const MoveInfo& b) {
    return a.cards == b.cards && a.type == b.type && a.length == b.length && a.beat_value == b.beat_value;
}
class MirrorBot : public PlayerController {
public:
    explicit MirrorBot(PlayerID seat) : bot(seat) {}
    void on_event(const GameKnowlege& view, const GameEvent& event) override {
        if (const auto* move = std::get_if<CardsMoved>(&event)) {
            if ((move->reason == CardMoveReason::Deal || move->reason == CardMoveReason::Exchange) &&
                move->from != P0Hand && move->to != P0Hand)
                require(!move->move.cards, "Private transfer exposed");
        }
        bot.receive_event(event);
        require(view.get_cards_in_Location(P0Hand) == bot.get_knowledge().get_cards_in_Location(P0Hand),
                "Inconsistent view");
    }
    std::size_t choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                            MoveOpportunity window, bool can_call) override {
        require(can_call == bot.can_announce_peyman(), "Wrong call eligibility");
        const bool bomb = window == MoveOpportunity::Bomb;
        const auto expected = bomb ? bot.announce_bomb() : bot.announce_move_to_table();
        const auto hand = view.get_cards_in_Location(P0Hand);
        const auto& face = view.get_table_face();
        const auto wish = view.get_wish();
        const bool forced = !bomb && wish && std::any_of(legal.begin(), legal.end(), [&](const MoveInfo& m) {
            return contains_rank(m.cards, *wish);
        });
        for (const auto& m : legal) {
            if (m.cards) {
                require(((m.cards & CARD_BITS_MASK) & ~hand) == 0 && beats(m, face), "Illegal play offered");
                require(!bomb || m.type == Bomb, "Non-bomb interrupt offered");
                require(!forced || contains_rank(m.cards, *wish), "Wish bypass offered");
            } else
                require(face.length && !forced, "Illegal pass offered");
        }
        auto it =
            std::find_if(legal.begin(), legal.end(), [&](const MoveInfo& m) { return same(m, expected); });
        require(it != legal.end(), "Built-in decision missing from legal actions");
        return static_cast<std::size_t>(it - legal.begin());
    }
    std::array<CardStack, 3> choose_exchange(const GameKnowlege&) override { return bot.announce_change(); }
    bool call_peyman(const GameKnowlege&, CallWindow window) override {
        return window == CallWindow::FirstEight ? bot.announce_grand_peyman() : bot.announce_peyman();
    }
    std::optional<CardType> choose_wish(const GameKnowlege&) override { return bot.announce_wish(); }
    PlayerID choose_dragon_recipient(const GameKnowlege&) override { return 1; }
    Player bot;
};

std::string history(const Game& game) {
    std::ostringstream log;
    auto* old = std::cout.rdbuf(log.rdbuf());
    game.get_knowledge().print_history();
    std::cout.rdbuf(old);
    return log.str();
}

void compare_self_play() {
    for (PlayerID seat = 0; seat < 4; ++seat) {
        MirrorBot controller(seat);
        Game original(158 + seat), attached(158 + seat);
        attached.set_controller(seat, &controller);
        require(original.play_to(500) == attached.play_to(500), "Controller changed the score");
        require(history(original) == history(attached), "Controller changed the game history");
    }
}

class OpeningSeat : public MirrorBot {
public:
    OpeningSeat(PlayerID seat, PlayerID opener) : MirrorBot(seat), relative_opener((opener - seat + 4) % 4) {}

    std::array<CardStack, 3> choose_exchange(const GameKnowlege& view) override {
        const auto hand = view.get_cards_in_Location(P0Hand);
        const auto mahjong = cardBit(Cards::Mahjong);
        auto other_cards = hand & ~mahjong;
        std::array<CardStack, 3> gifts;
        for (auto& gift : gifts)
            gift = cardBit(pop_lsb(other_cards));
        if ((hand & mahjong) && relative_opener != 0)
            gifts[3 - relative_opener] = mahjong;
        return gifts;
    }

    std::size_t choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                            MoveOpportunity window, bool can_call) override {
        if (view.get_last_player() >= 0)
            return MirrorBot::choose_move(view, legal, window, can_call);
        require(relative_opener == 0 && view.get_turn() == 0 && window == MoveOpportunity::Turn &&
                    (view.get_cards_in_Location(P0Hand) & cardBit(Cards::Mahjong)),
                "Opening move requested from a player without the post-exchange Mahjong");
        const auto lead = std::find_if(legal.begin(), legal.end(), [](const MoveInfo& move) {
            return move.cards && !(move.cards & cardBit(Cards::Mahjong));
        });
        require(lead != legal.end(), "Mahjong holder could not lead another card");
        opened = true;
        return static_cast<std::size_t>(lead - legal.begin());
    }

    bool opened = false;

private:
    PlayerID relative_opener;
};

void mahjong_holder_opens() {
    // On the same deal the holder keeps Mahjong once and gives it to each of the other seats once.
    for (PlayerID opener = 0; opener < 4; ++opener) {
        Game game(613);
        std::array<OpeningSeat, 4> seats{{{0, opener}, {1, opener}, {2, opener}, {3, opener}}};
        for (PlayerID seat = 0; seat < 4; ++seat)
            game.set_controller(seat, &seats[seat]);
        game.play_round();
        require(seats[opener].opened, "Mahjong holder did not receive the opening move");
    }
}

class Choice : public MirrorBot {
public:
    Choice() : MirrorBot(1) {}
    std::size_t choose_move(const GameKnowlege&, const std::vector<MoveInfo>& legal, MoveOpportunity window,
                            bool) override {
        ++prompts;
        offered = legal;
        if (invalid)
            return legal.size();
        if (window == MoveOpportunity::Bomb || pass) {
            require(!legal.back().cards, "Expected a decline or pass");
            return legal.size() - 1;
        }
        return 0;
    }
    std::array<CardStack, 3> choose_exchange(const GameKnowlege& view) override {
        const auto cards = MirrorBot::choose_exchange(view);
        return invalid ? std::array<CardStack, 3>{cards[0], cards[0], cards[0]} : cards;
    }
    std::optional<CardType> choose_wish(const GameKnowlege&) override { return std::nullopt; }
    PlayerID choose_dragon_recipient(const GameKnowlege&) override { return 3; }
    unsigned prompts = 0;
    bool pass = false, invalid = false;
    std::vector<MoveInfo> offered;
};

void choices_and_validation() {
    Choice c;
    Player player(1);
    player.set_controller(&c);
    const CardStack fours = CardStack{15} << static_cast<int>(Cards::Blue4);
    const CardStack hand = fours | cardBit(Cards::Blue8) | cardBit(Cards::Dragon);
    player.receive_event(CardsMoved{Unkown, P0Hand, {hand}, 6, CardMoveReason::Deal, 0});
    require(!player.announce_bomb().cards && c.prompts == 0, "Prompted to interrupt an empty table");
    require(!player.choose_wish(), "Could not skip a wish");
    require(player.where_give_dragon_stack() == 0, "Wrong global recipient for the left opponent");
    player.announce_move_to_table();
    require(std::none_of(c.offered.begin(), c.offered.end(), [](const auto& m) { return !m.cards; }),
            "Pass offered on lead");
    const MoveInfo lead = {cardBit(Cards::Green6), Single, Beat_Value::Six, 1};
    player.receive_event(CardsMoved{Unkown, P2Hand, {}, 1, CardMoveReason::Deal, 2});
    player.receive_event(CardsMoved{P2Hand, Table, lead, 1, CardMoveReason::Play, 2});
    c.pass = true;
    require(!player.announce_move_to_table().cards, "Voluntary pass failed");
    player.receive_event(WishChosen{2, CardType::Four});
    require(!player.announce_bomb().cards && c.offered.size() == 2, "Voluntary bomb decline failed");
    c.pass = false;
    require(player.announce_move_to_table().cards == fours && c.offered.size() == 1,
            "Wished bomb was optional on turn");
    c.invalid = true;
    bool rejected_move = false, rejected_exchange = false;
    try {
        player.announce_move_to_table();
    } catch (const std::out_of_range&) {
        rejected_move = true;
    }
    try {
        player.announce_change();
    } catch (const std::invalid_argument&) {
        rejected_exchange = true;
    }
    require(rejected_move && rejected_exchange && player.how_many_cards_in_hand() == 6,
            "Invalid choice mutated hand");
    player.set_controller(nullptr);
    require(player.announce_wish() == CardType::Two && player.announce_bomb().cards == fours,
            "Could not restore built-in bot");
}
} // namespace

int main() {
    try {
        choices_and_validation();
        mahjong_holder_opens();
        compare_self_play();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

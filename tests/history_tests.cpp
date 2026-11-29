#include "game.h"
#include "cards.h"

#include <iostream>
#include <sstream>
#include <stdexcept>
#include <type_traits>

namespace {
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

struct CaptureOutput {
    std::ostringstream output;
    explicit CaptureOutput(std::streambuf* target = nullptr)
        : previous(std::cout.rdbuf(target ? target : output.rdbuf())) {}
    ~CaptureOutput() { std::cout.rdbuf(previous); }
private:
    std::streambuf* previous;
};

struct ObservedLog : std::streambuf {
    explicit ObservedLog(const GameKnowlege& state) : state(state) {}
    std::string text;
    std::size_t events_at_first_write = 0;
private:
    const GameKnowlege& state;
    int_type overflow(int_type c) override {
        if (!traits_type::eq_int_type(c, traits_type::eof())) {
            if (text.empty()) events_at_first_write = state.get_history().size();
            text.push_back(traits_type::to_char_type(c));
        }
        return traits_type::not_eof(c);
    }
};

bool same_move(const MoveInfo& first, const MoveInfo& second) {
    return first.cards == second.cards && first.type == second.type &&
        first.beat_value == second.beat_value && first.length == second.length;
}

PlayerID relative(PlayerID player, PlayerID viewer) {
    return player < 0 ? player : (player + 4 - viewer) % 4;
}

Locations relative_location(Locations location, PlayerID viewer) {
    const int value = static_cast<int>(location);
    if (location >= Locations::P0Hand && location <= Locations::P3Hand) {
        return static_cast<Locations>(relative(value - Locations::P0Hand, viewer) + Locations::P0Hand);
    }
    if (location >= Locations::P0Bank && location <= Locations::P3Bank) {
        return static_cast<Locations>(relative(value - Locations::P0Bank, viewer) + Locations::P0Bank);
    }
    return location;
}

void require_same_event(const GameEvent& first, const GameEvent& second) {
    require(first.index() == second.index(), "Event order or event type changed");
    std::visit([&](const auto& value) {
        using Event = std::decay_t<decltype(value)>;
        const auto& other = std::get<Event>(second);
        if constexpr (std::is_same_v<Event, CardsMoved>) {
            require(value.from == other.from && value.to == other.to && value.count == other.count &&
                value.reason == other.reason && value.player == other.player && same_move(value.move, other.move),
                "Card transfer changed in history");
        }
        else if constexpr (std::is_same_v<Event, RoundStarted>) {
            require(value.standings == other.standings, "Starting scores changed in history");
        }
        else if constexpr (std::is_same_v<Event, RoundScored>) {
            require(value.points == other.points, "Round points changed in history");
        }
        else {
            require(value.player == other.player, "Player identity changed in history");
            if constexpr (std::is_same_v<Event, WishChosen>) {
                require(value.rank == other.rank, "Wish rank changed in history");
            }
        }
    }, first);
}

void require_same_state(const GameKnowlege& first, const GameKnowlege& second) {
    require(first.get_card_locations() == second.get_card_locations(), "Replayed card locations differ");
    require(first.get_cards_in_hands() == second.get_cards_in_hands(), "Replayed hand counts differ");
    require(first.get_standings() == second.get_standings(), "Replayed scores differ");
    require(first.get_peyman() == second.get_peyman(), "Replayed Peyman calls differ");
    require(first.get_grand_peyman() == second.get_grand_peyman(), "Replayed Grand Peyman calls differ");
    require(first.get_turn() == second.get_turn() && first.get_last_player() == second.get_last_player(),
        "Replayed turn information differs");
    require(first.get_first_finisher() == second.get_first_finisher(), "Replayed first finisher differs");
    require(first.get_wish() == second.get_wish(), "Replayed wish differs");
    require(first.get_consecutive_passes() == second.get_consecutive_passes(), "Replayed pass count differs");
    require(same_move(first.get_table_face(), second.get_table_face()), "Replayed table combination differs");
    for (int location = 0; location <= Locations::Unkown; ++location) {
        require(first.get_points_in_Location(static_cast<Locations>(location)) ==
            second.get_points_in_Location(static_cast<Locations>(location)), "Replayed card points differ");
    }
    require(first.get_history().size() == second.get_history().size(), "Replayed history size differs");
}

void check_private_events() {
    const CardStack card = cardBit(Cards::BlueAce);
    const GameEvent deal = CardsMoved{Locations::Unkown, Locations::P2Hand, {card}, 1, CardMoveReason::Deal, 2};
    const GameEvent exchange = CardsMoved{Locations::P0Hand, Locations::P2Hand, {card}, 1, CardMoveReason::Exchange, 0};
    for (PlayerID viewer = 0; viewer < 4; ++viewer) {
        const auto dealt = std::get<CardsMoved>(event_for_player(deal, viewer));
        const auto passed = std::get<CardsMoved>(event_for_player(exchange, viewer));
        require(dealt.move.cards == (viewer == 2 ? card : 0), "Deal exposed another player's card");
        require(passed.move.cards == (viewer == 0 || viewer == 2 ? card : 0), "Exchange exposed a private card");
        require(dealt.count == 1 && passed.count == 1, "Redaction lost public hand counts");
        require(dealt.to == relative_location(Locations::P2Hand, viewer), "Deal used the wrong local seat");
        require(passed.from == relative_location(Locations::P0Hand, viewer) &&
            passed.to == relative_location(Locations::P2Hand, viewer), "Exchange used the wrong local seats");
        const auto called = std::get<PeymanCalled>(event_for_player(PeymanCalled{3}, viewer));
        require(called.player == relative(3, viewer), "Call used the wrong local seat");
        const auto scored = std::get<RoundScored>(event_for_player(RoundScored{{15, 85}}, viewer));
        require(scored.points[0] == (viewer % 2 == 0 ? 15 : 85), "Score used the wrong team");
    }
}

void check_state_transitions() {
    GameKnowlege knowledge;
    knowledge.apply_event(RoundStarted{{100, 200}});
    const CardStack straight = cardBit(Cards::Mahjong) | cardBit(Cards::Blue2) |
        cardBit(Cards::Green3) | cardBit(Cards::Red4) | cardBit(Cards::Black5);
    knowledge.apply_event(CardsMoved{Locations::Unkown, Locations::P0Hand,
        {straight | cardBit(Cards::BlueAce)}, 6, CardMoveReason::Deal, 0});
    knowledge.apply_event(CardsMoved{Locations::P0Hand, Locations::Table,
        {straight, MoveType::Straight, Beat_Value::Mahjong, 5}, 5, CardMoveReason::Play, 0});
    knowledge.apply_event(WishChosen{0, CardType::Two});
    knowledge.apply_event(CardsMoved{Locations::Table, Locations::P0Bank,
        {straight}, 5, CardMoveReason::TrickCollection, 0});
    require(knowledge.get_wish() == CardType::Two, "Collecting Mahjong's straight fulfilled a new wish");

    knowledge.apply_event(CardsMoved{Locations::Unkown, Locations::P1Hand,
        {cardBit(Cards::Green2) | cardBit(Cards::RedAce)}, 2, CardMoveReason::Deal, 1});
    knowledge.apply_event(CardsMoved{Locations::P1Hand, Locations::Table,
        {cardBit(Cards::Green2), MoveType::Single, Beat_Value::Two, 1}, 1, CardMoveReason::Play, 1});
    require(!knowledge.get_wish(), "A played natural two did not fulfill the wish");
    knowledge.apply_event(CardsMoved{Locations::Unkown, Locations::P2Hand,
        {cardBit(Cards::Phoenix) | cardBit(Cards::Blue9)}, 2, CardMoveReason::Deal, 2});
    const MoveInfo phoenix{cardBit(Cards::Phoenix) | (CardStack{2} << 60),
        MoveType::Single, Beat_Value::Two, 1};
    knowledge.apply_event(CardsMoved{Locations::P2Hand, Locations::Table,
        phoenix, 1, CardMoveReason::Play, 2});
    require(same_move(std::get<CardsMoved>(knowledge.get_history().back()).move, phoenix),
        "History lost Phoenix's resolved value");

    knowledge.apply_event(TurnChanged{0});
    knowledge.apply_event(Passed{0});
    require(knowledge.get_consecutive_passes() == 1, "Pass was not applied");
    knowledge.apply_event(PeymanCalled{0});
    knowledge.apply_event(GrandPeymanCalled{3});
    knowledge.apply_event(RoundScored{{50, -100}});
    require(knowledge.get_standings() == Standings{150, 100}, "Round score was not applied");
    const auto previous_size = knowledge.get_history().size();
    knowledge.apply_event(RoundStarted{{150, 100}});
    require(knowledge.get_history().size() == previous_size + 1, "New round erased previous history");
    require(knowledge.get_peyman() == Peyman{} && knowledge.get_grand_peyman() == GrandPeyman{} &&
        knowledge.get_cards_in_hands() == std::array<int, 4>{} && knowledge.get_consecutive_passes() == 0,
        "New round did not reset round state");
}

void check_exchange_selection() {
    Player player(0);
    const CardStack hand = cardBit(Cards::Dog) | cardBit(Cards::Phoenix) |
        cardBit(Cards::Mahjong) | cardBit(Cards::Blue2);
    player.receive_event(CardsMoved{Locations::Unkown, Locations::P0Hand, {hand}, 4, CardMoveReason::Deal, 0});
    const auto selected = player.announce_change();
    require(selected == player.announce_change() && player.how_many_cards_in_hand() == 4,
        "Exchange selection changed the hand");
    for (int target = 1; target <= 3; ++target) {
        player.receive_event(CardsMoved{Locations::P0Hand, static_cast<Locations>(target),
            {selected[target - 1]}, 1, CardMoveReason::Exchange, 0});
    }
    require(player.how_many_cards_in_hand() == 1 &&
        player.get_knowledge().get_cards_in_Location(Locations::P0Hand) == cardBit(Cards::Blue2),
        "Accepted exchanges did not update the hand exactly once");
}

void check_game_replay() {
    CaptureOutput capture;
    for (unsigned seed = 0; seed < 8; ++seed) {
        Game game(seed);
        game.play_game<false>(500);
        const auto& history = game.get_knowledge().get_history();
        require(std::holds_alternative<RoundStarted>(history.front()) &&
            std::holds_alternative<RoundScored>(history.back()), "Round boundaries are missing");
        GameKnowlege replay;
        std::array<GameKnowlege, 4> views;
        for (const GameEvent& event : history) {
            replay.apply_event(event);
            const auto counts = replay.get_cards_in_hands();
            for (PlayerID id = 0; id < 4; ++id) {
                require(counts[id] == popcount(replay.get_cards_in_Location(static_cast<Locations>(id))),
                    "Authoritative hand count diverged during replay");
                const GameEvent projected = event_for_player(event, id);
                views[id].apply_event(projected);
                const auto& actual = game.get_player_knowledge(id).get_history().at(views[id].get_history().size() - 1);
                require_same_event(projected, actual);
                if (const auto* moved = std::get_if<CardsMoved>(&event)) {
                    const bool visible = moved->reason != CardMoveReason::Deal &&
                        moved->reason != CardMoveReason::Exchange;
                    const bool participant = moved->to == id ||
                        (moved->reason == CardMoveReason::Exchange && moved->from == id);
                    const auto& received = std::get<CardsMoved>(actual);
                    require(received.move.cards == ((visible || participant) ? moved->move.cards : 0),
                        "Player history leaked a private card or lost a public play");
                }
                require(views[id].get_cards_in_hands()[0] ==
                    popcount(views[id].get_cards_in_Location(Locations::P0Hand)), "Player's own hand is incomplete");
                const auto locations = views[id].get_card_locations();
                const auto full_locations = replay.get_card_locations();
                for (int card = 0; card < static_cast<int>(Cards::Count); ++card) {
                    require(locations[card] == Locations::Unkown ||
                        locations[card] == relative_location(full_locations[card], id),
                        "Player remembers a card in the wrong location");
                }
            }
        }
        require_same_state(replay, game.get_knowledge());
        for (PlayerID id = 0; id < 4; ++id) {
            require_same_state(views[id], game.get_player_knowledge(id));
        }
    }
}

void check_deferred_log() {
    Game game(12345);
    const auto& knowledge = game.get_knowledge();
    ObservedLog console(knowledge);
    {
        CaptureOutput capture(&console);
        game.play_game<true>(500);
    }
    require(console.events_at_first_write == knowledge.get_history().size(),
        "Console output started before the match finished");

    CaptureOutput replay;
    knowledge.print_history();
    const auto events = replay.output.str();
    require(events.find("Round started.\n") == 0 && console.text.compare(0, events.size(), events) == 0,
        "Console transcript differs from the recorded game history");
    require(console.text.find("Team ", events.size()) == events.size(), "Winner was not printed after the replay");
}
}

int main() {
    try {
        check_private_events();
        check_state_transitions();
        check_exchange_selection();
        check_game_replay();
        check_deferred_log();
        std::cout << "Event privacy, transitions, selection and eight full-game replays passed.\n";
    }
    catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}

#include "lookahead_policy.h"
#include "game.h"
#include "move_generation.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>

namespace {
using namespace toranj_ai;
void require(bool condition, const char* message) {
    if (!condition)
        throw std::runtime_error(message);
}

GameKnowlege private_view(CardStack hidden) {
    GameKnowlege view;
    const CardStack hand = cardBit(Cards::Phoenix) | cardBit(Cards::Blue3) | cardBit(Cards::Green4) |
                           cardBit(Cards::Red5) | cardBit(Cards::Black6);
    view.apply_event(event_for_player(CardsMoved{Unkown, P0Hand, {hand}, 5, CardMoveReason::Deal, 0}, 0));
    view.apply_event(event_for_player(CardsMoved{Unkown, P1Hand, {hidden}, 1, CardMoveReason::Deal, 1}, 0));
    return view;
}

void encodings() {
    auto a = private_view(cardBit(Cards::Dragon)), b = private_view(cardBit(Cards::BlueAce));
    MoveFeatures features, other;
    require(features.observe(a, MoveOpportunity::Turn) == other.observe(b, MoveOpportunity::Turn),
            "A hidden opponent card changed the network input");
    require(features.observe(a, MoveOpportunity::Turn) != other.observe(b, MoveOpportunity::Bomb),
            "Turn and bomb opportunities are indistinguishable");
    const auto hand = a.get_cards_in_Location(P0Hand);
    const auto moves = generate_moves(hand);
    int interpretations = 0;
    for (const auto& move : moves) {
        if (move.type == Straight && (move.cards & CARD_BITS_MASK) == hand) {
            const auto x = features.encode(move);
            require(x[Finished] == 1 && x[Groups] == 0, "Going out was not encoded");
            require(x[PhoenixRank] == static_cast<float>(move.cards >> 60) / 16.f,
                    "Lost the Phoenix assignment");
            require(x[Rank] == static_cast<int>(move.beat_value) / 16.f, "Lost the combination rank");
            ++interpretations;
        }
    }
    require(interpretations == 2 && features.encode({})[IsPass] == 1, "Missing alternate straight or pass");
    HandPartitions covers;
    covers.prepare(hand);
    require(covers.minimum(hand) == 1 && covers.minimum(0) == 0, "Wrong exact hand partition");
    const auto split = hand & ~cardBit(Cards::Phoenix);
    covers.prepare(split);
    require(covers.minimum(split) == 4, "A cached partition uses a card already played");
    const auto bomb = CardStack{15} << static_cast<int>(Cards::Blue8);
    covers.prepare(bomb | cardBit(Cards::Dog));
    require(covers.minimum(bomb) == 1 && covers.minimum(bomb | cardBit(Cards::Dog)) == 2,
            "New round reused a different hand partition");
}

void inference(const std::filesystem::path& file) {
    MoveModel model(file);
    MoveFeatures features;
    const auto view = private_view(cardBit(Cards::Dragon));
    const auto state = features.observe(view, MoveOpportunity::Turn);
    const auto moves = generate_moves(view.get_cards_in_Location(P0Hand));
    const auto h = model.width();
    // Independent dense reference in the trainer's matrix layout.
    std::ifstream stream(file, std::ios::binary);
    stream.seekg(20);
    std::vector<float> w((state_size + MoveActionSize + 2) * h + MoveActionSize);
    stream.read(reinterpret_cast<char*>(w.data()), static_cast<std::streamsize>(w.size() * sizeof(float)));
    require(static_cast<bool>(stream), "Model size mismatch");
    const auto* wa = w.data() + state_size * h;
    const auto* bias = wa + MoveActionSize * h;
    const auto* out = bias + h;
    const auto* skip = out + h;
    std::vector<float> context, scratch;
    model.context(state, context);
    for (const auto& move : moves) {
        const auto action = features.encode(move);
        double expected = 0;
        for (unsigned j = 0; j < h; ++j) {
            double z = bias[j];
            for (int i = 0; i < state_size; ++i)
                z += static_cast<double>(state[i]) * w[i * h + j];
            for (int i = 0; i < MoveActionSize; ++i)
                z += static_cast<double>(action[i]) * wa[i * h + j];
            expected += std::max(0., z) * out[j];
        }
        for (int i = 0; i < MoveActionSize; ++i)
            expected += static_cast<double>(action[i]) * skip[i];
        require(std::abs(expected - model.score(context, action, scratch)) < 1e-4,
                "Native and dense scores disagree");
    }
}

// The trainer's cross-language test scores the same feature vectors in NumPy.
void print_model_scores(const std::filesystem::path& file) {
    MoveModel model(file);
    std::vector<float> context, scratch;
    std::cout << std::setprecision(9);
    for (int sample = 0; sample < 8; ++sample) {
        State state{};
        for (int i = 0; i < state_size; ++i)
            state[i] = ((i * 7 + sample * 3) % 23 - 11) / 16.f;
        model.context(state, context);
        for (int choice : {0, 1}) {
            Action action{};
            for (int i = 0; i < ActionSize; ++i)
                action[i] = ((i * (3 + choice) + sample * 5) % 17 - 8) / 16.f;
            std::cout << model.score(context, action, scratch) << '\n';
        }
    }
}

void strategic_features() {
    auto a = private_view(cardBit(Cards::Dragon)), b = private_view(cardBit(Cards::BlueAce));
    MoveFeatures x, y;
    Gifts gifts{cardBit(Cards::Blue3), 0, 0};
    require(x.observe_strategy(a, gifts) == y.observe_strategy(b, gifts), "Hidden cards leaked into exchanges");
    for (auto kind : {DecisionKind::Grand, DecisionKind::EarlyPeyman, DecisionKind::LatePeyman}) {
        require(x.strategy(kind, 1) == y.strategy(kind, 1) && x.strategy(kind, 1) != x.strategy(kind, 0),
                "Call actions must be private and distinguishable");
    }
    auto gift = x.strategy(DecisionKind::GivePartner, static_cast<int>(Cards::Green4));
    require(gift[GiftSuit + Green] && gift[CopiesHeld] == .25f, "Wrong exchange recipient or suit features");
    require(x.strategy(DecisionKind::Wish, 3)[CopiesPrevious] == .25f, "Lost the previous private gift");
    require(x.strategy(DecisionKind::Wish, 14) != x.strategy(DecisionKind::Wish, 0), "Missing no-wish action");
    GameKnowlege bomb;
    auto cards = CardStack{15} << static_cast<int>(Cards::Blue8);
    bomb.apply_event(CardsMoved{Unkown, P0Hand, {cards}, 4, CardMoveReason::Deal, 0});
    x.observe_strategy(bomb, {});
    require(x.strategy(DecisionKind::GiveNext, static_cast<int>(Cards::Green8))[LosesBomb] == 1,
            "An exchange that breaks a bomb was missed");
}

void endgame_lookahead(const MoveModel& model) {
    const CardStack queens_and_kings = cardBit(Cards::BlueQueen) | cardBit(Cards::RedQueen) |
                                       cardBit(Cards::BlueKing) | cardBit(Cards::RedKing);
    const MoveInfo face{cardBit(Cards::Blue10) | cardBit(Cards::Green10) |
                        cardBit(Cards::BlueJack) | cardBit(Cards::GreenJack), PairSequence, Beat_Value::Ten, 4};
    const MoveInfo finish{queens_and_kings, PairSequence, Beat_Value::Queen, 4};
    const std::array<CardStack, 4> hands{queens_and_kings, cardBit(Cards::Red2),
                                        cardBit(Cards::Black3), cardBit(Cards::Dragon)};
    GameKnowlege view;
    view.apply_event(RoundStarted{{185, 260}});
    for (PlayerID seat = 0; seat < 4; ++seat) {
        const auto cards = seat == 3 ? hands[seat] | face.cards : hands[seat];
        view.apply_event(event_for_player(CardsMoved{Unkown, static_cast<Locations>(seat), {cards},
                                                     popcount(cards), CardMoveReason::Deal, seat}, 0));
    }
    // All other cards are already in a public pile when we observe this position.
    const auto banked = CARD_BITS_MASK & ~(hands[0] | hands[1] | hands[2] | hands[3] | face.cards);
    view.apply_event(CardsMoved{Table, P0Bank, {banked}, popcount(banked), CardMoveReason::TrickCollection, 0});
    view.apply_event(PeymanCalled{0});
    view.apply_event(CardsMoved{P3Hand, Table, face, 4, CardMoveReason::Play, 3});
    view.apply_event(TurnChanged{0});

    const Game sampled(view, hands);
    require(sampled.get_knowledge().get_cards_in_Location(P3Hand) == hands[3] &&
                sampled.get_knowledge().get_points_in_Location(P3Hand) == 25 &&
                sampled.get_knowledge().get_standings() == view.get_standings(),
            "Rollout lost the remaining cards, card points, or standings");
    require(sampled.get_player_knowledge(0).get_card_locations() == view.get_card_locations() &&
                sampled.get_player_knowledge(1).get_cards_in_Location(P0Hand) == hands[1] &&
                sampled.get_player_knowledge(1).get_cards_in_Location(P2Hand) == 0,
            "Rollout leaked a sampled hand across seats");

    const std::vector<MoveInfo> legal{finish, {}};
    ScoringPolicy baseline(&model);
    LookaheadPolicy improved(&model);
    const auto search = improved.analyze(view, legal, MoveOpportunity::Turn, false);
    require(baseline.choose_move(view, legal, MoveOpportunity::Turn, false) == 1 &&
                search.direct_move == 1 && search.best_move() == 0 && search.forecasts.size() == 2 &&
                search.forecasts[1].margin > search.forecasts[0].margin,
            "Lookahead passed up the pair sequence that would fulfil a Peyman");
    require(improved.analyze(view, legal, MoveOpportunity::Bomb, false).forecasts.empty(),
            "Search ran during a bomb interrupt");
}

void controlled_joint(const std::filesystem::path& file) {
    MoveModel model(file);
    require(model.joint(), "Expected a joint policy");
    ScoringPolicy policy(&model);
    GameKnowlege view;
    const auto aces = CardStack{15} << static_cast<int>(Cards::BlueAce);
    const auto hand = aces | cardBit(Cards::Dragon) | cardBit(Cards::Green4) |
                      cardBit(Cards::Red5) | cardBit(Cards::Black6);
    view.apply_event(CardsMoved{Unkown, P0Hand, {hand}, 8, CardMoveReason::Deal, 0});
    for (auto window : {CallWindow::FirstEight, CallWindow::BeforeExchange, CallWindow::BeforeAction})
        require(!policy.call_peyman(view, window), "The model's decline was ignored");
    const auto gifts = policy.choose_exchange(view);
    const auto together = gifts[0] | gifts[1] | gifts[2];
    require(popcount(together) == 3 && (together & aces) == together,
            "The network must select three distinct legal gifts");
    require(policy.choose_wish(view) == CardType::Ace, "The model's wish was ignored");
    GameKnowlege exchange;
    exchange.apply_event(CardsMoved{Unkown, P0Hand, {hand | cardBit(Cards::Dog)}, 9, CardMoveReason::Deal, 0});
    exchange.apply_event(GrandPeymanCalled{1});
    LookaheadPolicy lookahead(&model);
    const auto learned_gifts = lookahead.choose_exchange(exchange);
    require(learned_gifts == policy.choose_exchange(exchange) &&
                ((learned_gifts[0] | learned_gifts[1] | learned_gifts[2]) & cardBit(Cards::Dog)) == 0,
            "Lookahead overrode the model's exchange decision");
    endgame_lookahead(model);

    GameKnowlege finish;
    const std::array<Cards, 4> cards{Cards::Blue7, Cards::Red3, Cards::Green2, Cards::Black4};
    for (int i = 0; i < 4; ++i)
        finish.apply_event(CardsMoved{Unkown, static_cast<Locations>(i), {cardBit(cards[i])}, 1, CardMoveReason::Deal, i});
    const MoveInfo two{cardBit(cards[2]), Single, Beat_Value::Two, 1};
    finish.apply_event(CardsMoved{P2Hand, Table, two, 1, CardMoveReason::Play, 2});
    const MoveInfo seven{cardBit(cards[0]), Single, Beat_Value::Seven, 1};
    require(policy.choose_move(finish, {{}, seven}, MoveOpportunity::Turn, false) == 1 &&
            policy.scores()[0] > policy.scores()[1], "A winning double finish was passed up");
}

class MovesOnly final : public MovePolicy {
public:
    std::size_t choose_move(const GameKnowlege&, const std::vector<MoveInfo>& legal, MoveOpportunity,
                            bool) override {
        ++decisions;
        for (std::size_t i = legal.size(); i > 0; --i)
            if (legal[i - 1].cards)
                return i - 1;
        return 0;
    }
    int decisions = 0;
};
void other_decisions_stay_classic() {
    MovesOnly mirror;
    Game original(723), attached(723);
    for (int seat = 0; seat < 4; ++seat)
        attached.set_move_policy(seat, &mirror);
    original.play_round();
    attached.play_round();
    const auto& x = original.get_knowledge();
    const auto& y = attached.get_knowledge();
    require(mirror.decisions > 0 && x.get_standings() == y.get_standings() &&
                x.get_grand_peyman() == y.get_grand_peyman() && x.get_peyman() == y.get_peyman() &&
                x.get_history().size() == y.get_history().size(),
            "Move-only override altered another decision");
    for (std::size_t i = 0; i < x.get_history().size(); ++i) {
        require(x.get_history()[i].index() == y.get_history()[i].index(), "Move-only event order changed");
        if (const auto* event = std::get_if<CardsMoved>(&x.get_history()[i])) {
            const auto& other = std::get<CardsMoved>(y.get_history()[i]);
            require(event->move.cards == other.move.cards && event->to == other.to &&
                        event->from == other.from,
                    "Classic exchange, play or collection changed");
        }
    }
}
void dragon_gift() {
    // Only a last-place finisher hands their tricks on, so the gift goes to the opponent holding more cards.
    auto view = private_view(cardBit(Cards::BlueAce));
    ScoringPolicy policy;
    require(policy.choose_dragon_recipient(view) == 1, "The Azhdaha trick went to an opponent who is out");
    const CardStack four = cardBit(Cards::GreenAce) | cardBit(Cards::RedAce) | cardBit(Cards::BlackAce) |
                           cardBit(Cards::Dragon);
    view.apply_event(event_for_player(CardsMoved{Unkown, P3Hand, {four}, 4, CardMoveReason::Deal, 3}, 0));
    require(policy.choose_dragon_recipient(view) == 3, "The Azhdaha trick went to the opponent nearer to going out");
}
} // namespace

int main(int argc, char** argv) {
    try {
        if (argc == 3 && std::string(argv[1]) == "--scores") {
            print_model_scores(std::filesystem::u8path(argv[2]));
            return 0;
        }
        if (argc == 3 && std::string(argv[1]) == "--joint-check") {
            controlled_joint(std::filesystem::u8path(argv[2]));
            return 0;
        }
        if (argc != 2)
            throw std::invalid_argument("Expected a move model");
        encodings();
        strategic_features();
        inference(std::filesystem::u8path(argv[1]));
        other_decisions_stay_classic();
        dragon_gift();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

#include "lookahead_policy.h"
#include "game.h"
#include "move_generation.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <optional>
#include <random>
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
    // The bundled model predates the newer inputs, which the loader gives zero weights.
    std::ifstream stream(file, std::ios::binary);
    std::uint32_t states = 0;
    stream.seekg(8);
    stream.read(reinterpret_cast<char*>(&states), sizeof(states));
    stream.seekg(20);
    std::vector<float> w((states + MoveActionSize + 2) * h + MoveActionSize);
    stream.read(reinterpret_cast<char*>(w.data()), static_cast<std::streamsize>(w.size() * sizeof(float)));
    require(static_cast<bool>(stream) && states == legacy_state_size, "Model size mismatch");
    const auto* wa = w.data() + states * h;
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
            for (std::uint32_t i = 0; i < states; ++i)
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

// Batched scoring matches a double-precision reference on both kernels: width 64 takes the AVX2 hidden layer
// where the CPU has it, and width 40 takes the portable one. A candidate scores the same alone as in a batch.
void batched_scores() {
    for (unsigned width : {64u, 40u}) {
        std::mt19937 random(width);
        std::uniform_real_distribution<float> weight(-.3f, .3f);
        const auto draw = [&](std::size_t n) {
            std::vector<float> values(n);
            for (auto& v : values) v = weight(random);
            return values;
        };
        const auto ws = draw(std::size_t(state_size) * width), wa = draw(std::size_t(ActionSize) * width);
        const auto bias = draw(width), hidden = draw(std::size_t(width) * width), hbias = draw(width);
        const auto out = draw(width), skip = draw(ActionSize);
        const auto file = std::filesystem::temp_directory_path() / ("toranj-kernel-" + std::to_string(width) + ".bin");
        {
            std::ofstream stream(file, std::ios::binary);
            const std::uint32_t header[4] = {state_size, ActionSize, width, 2};
            stream.write("TICHUM03", 8);
            stream.write(reinterpret_cast<const char*>(header), sizeof(header));
            for (const auto* part : {&ws, &wa, &bias, &hidden, &hbias, &out, &skip})
                stream.write(reinterpret_cast<const char*>(part->data()), std::streamsize(part->size() * sizeof(float)));
        }
        const MoveModel model(file);
        std::filesystem::remove(file);
        State state{};
        for (auto& v : state) v = random() % 5 ? 0.f : weight(random);
        std::vector<Action> actions(7);
        for (auto& action : actions)
            for (auto& v : action) v = random() % 9 ? 0.f : weight(random);
        std::vector<float> context, scores, scratch;
        model.context(state, context);
        model.score_all(context, actions, scores, scratch);
        for (std::size_t k = 0; k < actions.size(); ++k) {
            std::vector<double> first(width), second(width);
            for (unsigned j = 0; j < width; ++j) {
                double z = bias[j];
                for (int i = 0; i < state_size; ++i) z += double(state[i]) * ws[std::size_t(i) * width + j];
                for (int i = 0; i < ActionSize; ++i) z += double(actions[k][i]) * wa[std::size_t(i) * width + j];
                first[j] = std::max(0., z);
            }
            double expected = 0;
            for (unsigned j = 0; j < width; ++j) {
                double z = hbias[j];
                for (unsigned i = 0; i < width; ++i) z += first[i] * hidden[std::size_t(i) * width + j];
                expected += std::max(0., z) * out[j];
            }
            for (int i = 0; i < ActionSize; ++i) expected += double(actions[k][i]) * skip[i];
            require(std::abs(expected - scores[k]) < 1e-4, "Batched scores disagree with the dense reference");
            require(model.score(context, actions[k], scratch) == scores[k], "A batch changed a candidate's score");
        }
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
    // Six allocations of the three hidden cards spread over four workers give the same forecasts.
    SearchConfig parallel_config;
    parallel_config.threads = 4;
    LookaheadPolicy parallel(&model, parallel_config);
    const auto spread = parallel.analyze(view, legal, MoveOpportunity::Turn, false);
    require(spread.forecasts.size() == search.forecasts.size() &&
                std::equal(spread.forecasts.begin(), spread.forecasts.end(), search.forecasts.begin(),
                           [](const MoveForecast& a, const MoveForecast& b) {
                               return a.index == b.index && a.margin == b.margin;
                           }),
            "Parallel rollouts changed the forecast");
}

// Plays a round with network bots and stops at a later turn of seat 0 that offers a choice.
struct Stop {};
struct Capture : ScoringPolicy {
    using ScoringPolicy::ScoringPolicy;
    const Game* game = nullptr;
    int wait = 0;
    std::optional<GameKnowlege> view;
    std::vector<MoveInfo> legal;
    std::array<CardStack, 4> hands{};
    bool could_call = false;
    std::size_t choose_move(const GameKnowlege& seen, const std::vector<MoveInfo>& options, MoveOpportunity window,
                            bool can_call) override {
        if (window == MoveOpportunity::Turn && options.size() > 1 && wait-- == 0) {
            view = seen;
            legal = options;
            could_call = can_call;
            for (int seat = 0; seat < 4; ++seat)
                hands[seat] = game->get_knowledge().get_cards_in_Location(static_cast<Locations>(P0Hand + seat));
            throw Stop{};
        }
        return ScoringPolicy::choose_move(seen, options, window, can_call);
    }
};

void belief_search(const MoveModel& model) {
    Game game(20261201);
    Capture observer(&model);
    observer.game = &game;
    observer.wait = 3;
    std::array<ScoringPolicy, 3> others{ScoringPolicy(&model), ScoringPolicy(&model), ScoringPolicy(&model)};
    game.set_controller(0, &observer);
    for (int seat = 1; seat < 4; ++seat) game.set_controller(seat, &others[seat - 1]);
    try {
        game.play_round();
    } catch (const Stop&) {
    }
    require(observer.view.has_value(), "The round ended before seat 0 had a later choice");
    const auto& view = *observer.view;

    // The replay visits exactly the other seats' plays, passes and bombs since the first turn, and each was
    // legal with the hands those seats really held.
    const auto& history = view.get_history();
    const auto round = std::find_if(history.rbegin(), history.rend(),
                                    [](const GameEvent& e) { return std::holds_alternative<RoundStarted>(e); });
    const auto play = std::find_if(std::prev(round.base()), history.end(),
                                   [](const GameEvent& e) { return std::holds_alternative<TurnChanged>(e); });
    int expected = 0;
    for (auto e = std::next(play); e != history.end(); ++e) {
        const auto* moved = std::get_if<CardsMoved>(&*e);
        const auto* pass = std::get_if<Passed>(&*e);
        expected += (moved && is_card_play(moved->reason) && moved->player != 0) || (pass && pass->player != 0);
    }
    int visited = 0;
    Game::replay_decisions(view, observer.hands, [&](PlayerID seat, const GameKnowlege& seen, CardStack hand,
                                                     MoveOpportunity window, const MoveInfo& made) {
        require(seat != 0 && seen.get_cards_in_Location(P0Hand) == hand, "The replay showed a seat the wrong hand");
        const auto legal = legal_moves(generate_moves(hand), hand, seen, window);
        require(std::any_of(legal.begin(), legal.end(), [&](const MoveInfo& option) {
                    return (option.cards & CARD_BITS_MASK) == (made.cards & CARD_BITS_MASK) && option.type == made.type;
                }), "A replayed choice was illegal with the hands that made it");
        ++visited;
    });
    require(expected > 0 && visited == expected, "The replay skipped or invented decisions");

    // Weighting allocations by plausibility gives the same forecasts on one worker as on four, both when the
    // weights pick allocations from a larger pool and when every drawn allocation counts with its weight.
    for (const int pool : {4, 1}) {
        auto config = table_search();
        config.belief = true;
        config.pool = pool;
        config.threads = 1;
        const auto single =
            LookaheadPolicy(&model, config).analyze(view, observer.legal, MoveOpportunity::Turn, false);
        config.threads = 4;
        const auto spread =
            LookaheadPolicy(&model, config).analyze(view, observer.legal, MoveOpportunity::Turn, false);
        require(!single.forecasts.empty() && single.choice == spread.choice &&
                    single.effective_samples == spread.effective_samples &&
                    std::equal(single.forecasts.begin(), single.forecasts.end(), spread.forecasts.begin(),
                               spread.forecasts.end(), [](const MoveForecast& a, const MoveForecast& b) {
                                   return a.index == b.index && a.margin == b.margin;
                               }),
                "Weighted search changed with the number of workers");
        require(single.effective_samples >= 1 && single.effective_samples <= config.samples + 1e-9,
                "Weighted allocations must be worth between one and all of the kept allocations");
    }
}

// Seat 0's first choice in a round where it may still call Peymān.
void call_search(const MoveModel& model) {
    std::optional<GameKnowlege> view;
    std::vector<MoveInfo> legal;
    for (std::uint32_t seed = 20261202; !view && seed < 20261242; ++seed) {
        Game game(seed);
        Capture observer(&model);
        observer.game = &game;
        std::array<ScoringPolicy, 3> others{ScoringPolicy(&model), ScoringPolicy(&model), ScoringPolicy(&model)};
        game.set_controller(0, &observer);
        for (int seat = 1; seat < 4; ++seat) game.set_controller(seat, &others[seat - 1]);
        try {
            game.play_round();
        } catch (const Stop&) {
        }
        if (observer.view && observer.could_call) {
            view = observer.view;
            legal = observer.legal;
        }
    }
    require(view.has_value(), "No deal gave seat 0 a choice while it could still call");

    // The call query that follows the move on the observer's turn is searched once, for that move.
    auto config = table_search();
    config.call_samples = 16;
    config.threads = 1;
    LookaheadPolicy single(&model, config);
    const auto move = single.choose_move(*view, legal, MoveOpportunity::Turn, true);
    const bool call = single.call_peyman(*view, CallWindow::BeforeAction);
    require(single.last_call() && single.last_call()->call == call, "The call on the observer's turn was not searched");
    const auto forecast = *single.last_call();
    single.call_peyman(*view, CallWindow::BeforeAction);
    require(!single.last_call(), "A call query without a new move reused the last search");
    // Declaring changes the round score by itself, so calling and skipping cannot forecast the same margin.
    require(forecast.call_margin != forecast.skip_margin, "The rollouts ignored the call");
    require(forecast.call == forecast.direct_call ||
                (forecast.call ? forecast.call_margin > forecast.skip_margin : forecast.skip_margin > forecast.call_margin),
            "The search overrode the network's call with a worse forecast");

    config.threads = 4;
    const auto spread = LookaheadPolicy(&model, config).analyze_call(*view, legal[move]);
    require(spread.call == forecast.call && spread.direct_call == forecast.direct_call &&
                spread.call_margin == forecast.call_margin && spread.skip_margin == forecast.skip_margin,
            "Call search changed with the number of workers");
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
    belief_search(model);
    call_search(model);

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
// A one-unit joint network that only weighs the recipient's remaining cards.
std::filesystem::path recipient_model(float weight) {
    const auto path = std::filesystem::temp_directory_path() /
                      ("toranj-dragon-" + std::to_string(weight > 0) + ".bin");
    std::ofstream out(path, std::ios::binary);
    const std::uint32_t header[] = {state_size, ActionSize, 1, 1};
    out.write("TICHUM03", 8);
    out.write(reinterpret_cast<const char*>(header), sizeof(header));
    std::vector<float> weights(state_size + ActionSize + 2 + ActionSize);
    weights[state_size + ActionSize + 2 + RecipientCards] = weight;
    out.write(reinterpret_cast<const char*>(weights.data()), static_cast<std::streamsize>(weights.size() * 4));
    return path;
}

void dragon_gift() {
    auto view = private_view(cardBit(Cards::BlueAce));
    const CardStack four = cardBit(Cards::GreenAce) | cardBit(Cards::RedAce) | cardBit(Cards::BlackAce) |
                           cardBit(Cards::Dragon);
    view.apply_event(event_for_player(CardsMoved{Unkown, P3Hand, {four}, 4, CardMoveReason::Deal, 3}, 0));
    MoveFeatures features;
    features.observe_strategy(view, {});
    const auto west = features.strategy(DecisionKind::Dragon, 3), east = features.strategy(DecisionKind::Dragon, 1);
    require(west[DragonGift] == 1 && west[RecipientCards] == 4 / 14.f && east[RecipientCards] == 1 / 14.f &&
                west[StrategyPrior] == 0, "Wrong or hand-set Azhdaha recipient features");
    require(ScoringPolicy().choose_dragon_recipient(view) == 1, "Policies without a joint network changed the gift");
    // The choice follows the network's learned weights, in either direction.
    const MoveModel more(recipient_model(1.f)), fewer(recipient_model(-1.f));
    require(more.joint() && ScoringPolicy(&more).choose_dragon_recipient(view) == 3 &&
                ScoringPolicy(&fewer).choose_dragon_recipient(view) == 1,
            "The Azhdaha gift ignored the network");
}

void played_cards() {
    GameKnowlege view;
    view.apply_event(RoundStarted{});
    view.apply_event(CardsMoved{Unkown, P0Hand, {cardBit(Cards::Blue3) | cardBit(Cards::Green4)}, 2,
                                CardMoveReason::Deal, 0});
    view.apply_event(CardsMoved{Unkown, P2Hand, {}, 3, CardMoveReason::Deal, 2});
    const MoveInfo seven{cardBit(Cards::Red7), Single, Beat_Value::Seven, 1};
    view.apply_event(CardsMoved{P2Hand, Table, seven, 1, CardMoveReason::Play, 2});
    MoveFeatures features;
    const auto state = features.observe(view, MoveOpportunity::Turn);
    require(state[PlayedCards + 56 * 2 + static_cast<int>(Cards::Red7)] == 1 &&
                std::count(state.begin() + PlayedCards, state.end(), 1.f) == 1,
            "The partner's play was not attributed to the partner");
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
        batched_scores();
        other_decisions_stay_classic();
        dragon_gift();
        played_cards();
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

#include "lookahead_policy.h"

#include "cards.h"
#include "game.h"
#include "move_generation.h"

#include <algorithm>
#include <iterator>
#include <numeric>
#include <stdexcept>

namespace tichu_ai {
namespace {
using Hands = std::array<CardStack, 4>;
constexpr int endgame_cards = 20;
constexpr int sample_limit = 8;
constexpr std::size_t ranked_candidates = 3;

bool same_move(const MoveInfo& a, const MoveInfo& b) {
    return a.cards == b.cards && a.type == b.type && a.beat_value == b.beat_value && a.length == b.length;
}

// The opening move is looked up in the regular engine's legal list, including its Simurgh assignment.
struct RolloutPolicy : ScoringPolicy {
    using ScoringPolicy::ScoringPolicy;
    std::optional<MoveInfo> opening;

    std::size_t choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                            MoveOpportunity window, bool can_call) override {
        if (!opening || window != MoveOpportunity::Turn)
            return ScoringPolicy::choose_move(view, legal, window, can_call);
        const auto move = std::find_if(legal.begin(), legal.end(), [&](const MoveInfo& candidate) {
            return same_move(candidate, *opening);
        });
        opening.reset();
        if (move == legal.end()) throw std::logic_error("Rollout lost a legal opening move");
        return static_cast<std::size_t>(move - legal.begin());
    }

    bool call_tichu(const GameKnowlege& view, CallWindow window) override {
        return view.get_first_finisher() < 0 && ScoringPolicy::call_tichu(view, window);
    }
};

struct WishConstraint {
    PlayerID seat;
    CardType rank;
    MoveInfo face;
    CardStack played_cards;
};

std::vector<WishConstraint> wish_constraints(const GameKnowlege& view) {
    const auto& history = view.get_history();
    const auto round = std::find_if(history.rbegin(), history.rend(), [](const GameEvent& event) {
        return std::holds_alternative<RoundStarted>(event);
    });
    if (round == history.rend()) return {};

    GameKnowlege replay;
    Hands played{};
    std::vector<WishConstraint> constraints;
    for (auto event = std::prev(round.base()); event != history.end(); ++event) {
        const auto* pass = std::get_if<Passed>(&*event);
        const auto* move = std::get_if<CardsMoved>(&*event);
        if (const auto rank = replay.get_wish()) {
            // A player must fulfill a wish on a normal turn if they can.
            const PlayerID seat = pass ? pass->player :
                move && move->reason == CardMoveReason::Play && !contains_rank(move->move.cards, *rank)
                    ? move->player : 0;
            if (seat != 0)
                constraints.push_back({seat, *rank, replay.get_table_face(), played[seat]});
        }
        if (move && is_card_play(move->reason)) played[move->player] |= move->move.cards & CARD_BITS_MASK;
        replay.apply_event(*event);
    }
    for (auto& c : constraints) c.played_cards = played[c.seat] & ~c.played_cards;
    return constraints;
}

bool compatible(const Hands& hands, const std::vector<WishConstraint>& constraints) {
    for (const auto& c : constraints) {
        const auto hand = hands[c.seat] | c.played_cards;
        if (!contains_rank(hand, c.rank)) continue;
        const auto moves = generate_moves(hand);
        if (std::any_of(moves.begin(), moves.end(), [&](const MoveInfo& move) {
                return beats(move, c.face) && contains_rank(move.cards, c.rank);
            })) return false;
    }
    return true;
}

std::vector<Hands> possible_hands(const GameKnowlege& view) {
    Hands visible{};
    const auto counts = view.get_cards_in_hands();
    std::array<int, 4> missing{};
    for (PlayerID seat = 0; seat < 4; ++seat) {
        visible[seat] = view.get_cards_in_Location(static_cast<Locations>(P0Hand + seat));
        missing[seat] = counts[seat] - popcount(visible[seat]);
        if (missing[seat] < 0) return {};
    }
    auto unknown = view.get_cards_in_Location(Unkown);
    if (missing[0] != 0 || popcount(unknown) != std::accumulate(missing.begin(), missing.end(), 0))
        return {};

    std::vector<int> deck;
    while (unknown) deck.push_back(pop_lsb(unknown));
    const auto constraints = wish_constraints(view);
    const auto face = view.get_table_face().cards;
    std::seed_seq seed{static_cast<std::uint32_t>(visible[0]), static_cast<std::uint32_t>(visible[0] >> 32),
                       static_cast<std::uint32_t>(face), static_cast<std::uint32_t>(face >> 32)};
    std::mt19937 rng(seed);
    const bool determined = std::count_if(missing.begin(), missing.end(), [](int n) { return n > 0; }) <= 1;
    std::vector<Hands> samples;
    for (int attempt = 0; attempt < (determined ? 1 : sample_limit * 4); ++attempt) {
        std::shuffle(deck.begin(), deck.end(), rng);
        Hands hands = visible;
        auto card = deck.begin();
        for (PlayerID seat = 1; seat < 4; ++seat)
            for (int n = 0; n < missing[seat]; ++n) hands[seat] |= cardBit(*card++);
        if (std::find(samples.begin(), samples.end(), hands) == samples.end() && compatible(hands, constraints)) {
            samples.push_back(hands);
            if (samples.size() == sample_limit) break;
        }
    }
    return samples;
}

int rollout(const Game& position, const MoveModel* model, const MoveInfo& move) {
    std::array<RolloutPolicy, 4> bots{RolloutPolicy(model), RolloutPolicy(model),
                                      RolloutPolicy(model), RolloutPolicy(model)};
    Game game = position;
    bots[0].opening = move;
    for (PlayerID seat = 0; seat < 4; ++seat) game.set_controller(seat, &bots[seat]);
    game.play_remaining_round();
    const auto score = game.get_knowledge().get_standings();
    return score[0] - score[1];
}
} // namespace

std::size_t LookaheadPolicy::choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                                         MoveOpportunity window, bool can_call) {
    const auto first = ScoringPolicy::choose_move(view, legal, window, can_call);
    if (window != MoveOpportunity::Turn || view.get_turn() != 0 || legal.size() <= 1) return first;

    const auto hand = view.get_cards_in_Location(P0Hand);
    const auto finishes = [&](const MoveInfo& move) { return (move.cards & CARD_BITS_MASK) == hand; };
    const auto counts = view.get_cards_in_hands();
    if (finishes(legal[first]) && view.get_first_finisher() == 2 && counts[1] && counts[3]) return first;
    const bool short_hand = std::any_of(counts.begin(), counts.end(), [](int n) { return 0 < n && n <= 3; });
    const bool endgame = short_hand && std::accumulate(counts.begin(), counts.end(), 0) <= endgame_cards;
    if (!endgame && (finishes(legal[first]) || std::none_of(legal.begin(), legal.end(), finishes))) return first;

    const auto samples = possible_hands(view);
    if (samples.empty()) return first;

    std::vector<std::size_t> order(legal.size());
    std::iota(order.begin(), order.end(), 0);
    std::stable_sort(order.begin(), order.end(), [&](std::size_t a, std::size_t b) {
        return scores()[a] > scores()[b];
    });
    std::vector<std::size_t> candidates{first};
    const auto add = [&](std::size_t index) {
        if (std::find(candidates.begin(), candidates.end(), index) == candidates.end()) candidates.push_back(index);
    };
    for (const auto index : order) {
        add(index);
        if (candidates.size() >= ranked_candidates) break;
    }
    const auto finish = std::find_if(order.begin(), order.end(), [&](std::size_t i) { return finishes(legal[i]); });
    if (finish != order.end()) add(*finish);
    if (!legal.back().cards) add(legal.size() - 1);

    const auto* continuation = model();
    // Very deep, dense checkpoints can still shortlist moves. Use the fast planner for their rollouts.
    if (continuation && continuation->width() * continuation->width() * continuation->dense_layers() > 1048576)
        continuation = nullptr;

    std::vector<long long> margins(candidates.size(), 0);
    for (const auto& hands : samples) {
        const Game position(view, hands);
        for (std::size_t i = 0; i < candidates.size(); ++i)
            margins[i] += rollout(position, continuation, legal[candidates[i]]);
    }
    const auto best = std::max_element(margins.begin(), margins.end());
    return candidates[best - margins.begin()];
}

Gifts LookaheadPolicy::choose_exchange(const GameKnowlege& view) {
    const auto dog = cardBit(Cards::Dog);
    const auto grand = view.get_grand_tichu();
    if (!(view.get_cards_in_Location(P0Hand) & dog)) return ScoringPolicy::choose_exchange(view);
    if (!grand[1] && !grand[3]) return complete_exchange(view, {}, grand[2]);

    if (grand[1] && grand[3]) {
        const auto ordinary = ScoringPolicy::choose_exchange(view);
        if (ordinary[0] == dog || ordinary[2] == dog) return ordinary;
    }
    Gifts gifts{};
    gifts[grand[1] ? 2 : 0] = dog;
    return complete_exchange(view, gifts);
}
} // namespace tichu_ai

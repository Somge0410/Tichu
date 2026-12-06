#include "lookahead_policy.h"

#include "cards.h"
#include "game.h"
#include "move_generation.h"

#include <algorithm>
#include <cmath>
#include <future>
#include <iterator>
#include <limits>
#include <numeric>
#include <random>
#include <stdexcept>
#include <thread>

namespace toranj_ai {
namespace {
using Hands = std::array<CardStack, 4>;
constexpr std::size_t rollout_matrix_budget = 4 * 512 * 512;

bool same_move(const MoveInfo& a, const MoveInfo& b) {
    return a.cards == b.cards && a.type == b.type && a.beat_value == b.beat_value && a.length == b.length;
}

// The opening move is looked up in the regular engine's legal list, including its Simurgh assignment. A set
// call decides the first call query, which follows the opening move on the observer's turn.
struct RolloutPolicy : ScoringPolicy {
    using ScoringPolicy::ScoringPolicy;
    std::optional<MoveInfo> opening;
    std::optional<bool> call;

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

    bool call_peyman(const GameKnowlege& view, CallWindow window) override {
        if (call) {
            const bool decided = *call;
            call.reset();
            return decided;
        }
        return view.get_first_finisher() < 0 && ScoringPolicy::call_peyman(view, window);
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
            PlayerID seat = 0;
            if (pass) seat = pass->player;
            else if (move && move->reason == CardMoveReason::Play && !contains_rank(move->move.cards, *rank))
                seat = move->player;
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

std::vector<Hands> possible_hands(const GameKnowlege& view, int sample_limit) {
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
            if (samples.size() == static_cast<std::size_t>(sample_limit)) break;
        }
    }
    return samples;
}

// Runs work(first, step) on up to `threads` workers, each taking every step-th item from first.
template <class Work>
void spread(std::size_t count, unsigned threads, const Work& work) {
    const auto workers = std::min<std::size_t>(std::max(1u, threads), count);
    if (workers <= 1) {
        work(0, 1);
        return;
    }
    std::vector<std::future<void>> jobs;
    for (std::size_t w = 1; w < workers; ++w)
        jobs.push_back(std::async(std::launch::async, [&work, w, workers] { work(w, workers); }));
    work(0, workers);
    for (auto& job : jobs) job.get();
}

// A played Simurgh single takes the value of the card it beat, so singles match on their cards alone.
bool same_choice(const MoveInfo& option, const MoveInfo& made) {
    if (!made.cards) return !option.cards;
    return (option.cards & CARD_BITS_MASK) == (made.cards & CARD_BITS_MASK) && option.type == made.type &&
           option.length == made.length && (made.type == MoveType::Single || option.beat_value == made.beat_value);
}

// Log-likelihood of the other seats' plays, passes and bombs this round if they held these hands, with the
// network as their model. Minus infinity when one of those choices would have been illegal.
double log_plausibility(const GameKnowlege& view, const Hands& hands, std::array<ScoringPolicy, 4>& judges,
                        const SearchConfig& config) {
    double total = 0;
    bool possible = true;
    // Hands only shrink during play, so each seat's combinations are generated once and then filtered.
    std::array<std::vector<MoveInfo>, 4> generated;
    std::array<CardStack, 4> generated_for{};
    Game::replay_decisions(view, hands, [&](PlayerID seat, const GameKnowlege& seen, CardStack hand,
                                            MoveOpportunity window, const MoveInfo& made) {
        if (!possible) return;
        auto& moves = generated[static_cast<std::size_t>(seat)];
        auto& held = generated_for[static_cast<std::size_t>(seat)];
        if (!held || (hand & ~held)) {
            moves = generate_moves(hand);
        } else if (hand != held) {
            moves.erase(std::remove_if(moves.begin(), moves.end(),
                                       [hand](const MoveInfo& move) { return (move.cards & CARD_BITS_MASK & ~hand) != 0; }),
                        moves.end());
        }
        held = hand;
        const auto legal = legal_moves(moves, hand, seen, window);
        const auto chosen = std::find_if(legal.begin(), legal.end(),
                                         [&](const MoveInfo& option) { return same_choice(option, made); });
        if (chosen == legal.end()) {
            possible = false;
            return;
        }
        if (legal.size() == 1) return;
        auto& judge = judges[static_cast<std::size_t>(seat)];
        judge.rank(seen, legal, window);
        const auto& scores = judge.scores();
        const double top = *std::max_element(scores.begin(), scores.end());
        double sum = 0;
        for (const float score : scores) sum += std::exp((score - top) / config.temperature);
        const double share = std::exp((scores[static_cast<std::size_t>(chosen - legal.begin())] - top) /
                                      config.temperature) / sum;
        total += std::log((1 - config.floor) * share + config.floor / static_cast<double>(legal.size()));
    });
    return possible ? total : -std::numeric_limits<double>::infinity();
}

// Systematic resampling: how often each allocation is drawn among `draws`, in proportion to exp(log weight).
std::vector<double> resample(const std::vector<double>& log_weights, int draws, std::uint32_t seed) {
    std::vector<double> counts(log_weights.size(), 0.);
    const double top = *std::max_element(log_weights.begin(), log_weights.end());
    if (!std::isfinite(top)) return counts;
    std::vector<double> weights(log_weights.size());
    double total = 0;
    for (std::size_t i = 0; i < weights.size(); ++i) total += weights[i] = std::exp(log_weights[i] - top);
    const double step = total / draws;
    std::mt19937 rng(seed);
    double next = std::uniform_real_distribution<double>(0., step)(rng);
    double cumulative = 0;
    for (std::size_t i = 0; i < weights.size(); ++i) {
        cumulative += weights[i];
        while (next < cumulative && next < total) {
            counts[i] += 1;
            next += step;
        }
    }
    return counts;
}

int rollout(const Game& position, std::array<RolloutPolicy, 4>& bots, const MoveInfo& move,
            std::optional<bool> call = std::nullopt) {
    Game game = position;
    bots[0].opening = move;
    bots[0].call = call;
    for (PlayerID seat = 0; seat < 4; ++seat) game.set_controller(seat, &bots[seat]);
    game.play_remaining_round();
    const auto score = game.get_knowledge().get_standings();
    return score[0] - score[1];
}

// Allocations of the hidden cards to play out, and how much each counts.
struct Allocations {
    std::vector<Hands> hands;
    std::vector<double> counts;
};

Allocations draw_allocations(const GameKnowlege& view, int wanted, const SearchConfig& config,
                             const MoveModel* model) {
    const bool belief = config.belief && model;
    const int pool = std::max(1, config.pool);
    Allocations drawn{possible_hands(view, belief ? wanted * pool : wanted), {}};
    auto& samples = drawn.hands;
    // Without belief every drawn allocation counts once.
    drawn.counts.assign(samples.size(), 1.);
    if (!belief || samples.size() <= 1) return drawn;
    std::vector<double> plausible(samples.size());
    spread(samples.size(), config.threads, [&](std::size_t first_sample, std::size_t step) {
        std::array<ScoringPolicy, 4> judges{ScoringPolicy(model), ScoringPolicy(model), ScoringPolicy(model),
                                            ScoringPolicy(model)};
        for (std::size_t s = first_sample; s < samples.size(); s += step)
            plausible[s] = log_plausibility(view, samples[s], judges, config);
    });
    std::vector<double> weights;
    const double top = *std::max_element(plausible.begin(), plausible.end());
    if (pool == 1 && std::isfinite(top)) {
        // Every drawn allocation is played out and counts with its plausibility.
        for (const double p : plausible) weights.push_back(std::exp(p - top));
    } else {
        const auto hand = view.get_cards_in_Location(P0Hand);
        weights = resample(plausible, wanted, static_cast<std::uint32_t>(hand ^ (hand >> 32)) ^ 0x9e3779b9u);
    }
    Allocations kept;
    for (std::size_t s = 0; s < samples.size(); ++s) {
        if (weights[s] == 0) continue;
        kept.hands.push_back(samples[s]);
        kept.counts.push_back(weights[s]);
    }
    // If no allocation explains the earlier plays, the evidence is unusable: fall back to the first draws.
    if (kept.hands.empty()) {
        samples.resize(std::min<std::size_t>(samples.size(), static_cast<std::size_t>(wanted)));
        drawn.counts.assign(samples.size(), 1.);
        return drawn;
    }
    return kept;
}

// Very deep, dense checkpoints can still shortlist moves. Their rollouts use the fast planner.
const MoveModel* rollout_model(const MoveModel* model) {
    if (model && model->width() * model->width() * model->dense_layers() > rollout_matrix_budget) return nullptr;
    return model;
}

// Weighted mean margin of each option over the allocations, and the option that beats option 0, the
// network's choice, by more than `confidence` standard errors on the same allocations.
struct Verdict {
    std::vector<double> means;
    double effective = 0;
    std::size_t best = 0;
};

Verdict compare(const std::vector<std::vector<int>>& margins, const std::vector<double>& counts,
                double confidence) {
    Verdict verdict;
    double total = 0, squared_counts = 0;
    for (const double count : counts) {
        total += count;
        squared_counts += count * count;
    }
    // Summing per allocation keeps the result independent of the number of workers.
    const std::size_t options = margins.front().size();
    for (std::size_t i = 0; i < options; ++i) {
        double sum = 0;
        for (std::size_t s = 0; s < margins.size(); ++s) sum += counts[s] * margins[s][i];
        verdict.means.push_back(sum / total);
    }
    // A drawn copy of an allocation adds no new information, so the error uses the effective number of
    // allocations.
    verdict.effective = total * total / squared_counts;
    double best_gain = 0;
    for (std::size_t i = 1; i < options; ++i) {
        double sum = 0, squares = 0;
        for (std::size_t s = 0; s < margins.size(); ++s) {
            const double gain = margins[s][i] - margins[s][0];
            sum += counts[s] * gain;
            squares += counts[s] * gain * gain;
        }
        const double mean = sum / total;
        const double error = margins.size() > 1 && verdict.effective > 1
                                 ? std::sqrt(std::max(0., squares / total - mean * mean) / (verdict.effective - 1))
                                 : 0.;
        if (mean > confidence * error && mean > best_gain) {
            best_gain = mean;
            verdict.best = i;
        }
    }
    return verdict;
}
} // namespace

SearchConfig table_search() {
    SearchConfig config;
    config.cards = 56;
    config.short_hand = 14;
    config.samples = 64;
    config.candidates = 4;
    config.confidence = 2;
    config.call_samples = 64;
    config.threads = std::max(1u, std::thread::hardware_concurrency());
    return config;
}

bool LookaheadPolicy::is_search_position(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                                         MoveOpportunity window, std::size_t direct_move, const SearchConfig& config) {
    if (window != MoveOpportunity::Turn || view.get_turn() != 0 || legal.size() <= 1) return false;
    const auto hand = view.get_cards_in_Location(P0Hand);
    const auto counts = view.get_cards_in_hands();
    const bool direct_finish = (legal[direct_move].cards & CARD_BITS_MASK) == hand;
    if (direct_finish && view.get_first_finisher() == 2 && counts[1] && counts[3]) return false;
    const bool short_hand = std::any_of(counts.begin(), counts.end(),
                                        [&](int n) { return 0 < n && n <= config.short_hand; });
    if (short_hand && std::accumulate(counts.begin(), counts.end(), 0) <= config.cards) return true;
    return !direct_finish && std::any_of(legal.begin(), legal.end(), [&](const MoveInfo& move) {
        return (move.cards & CARD_BITS_MASK) == hand;
    });
}

std::size_t LookaheadPolicy::choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                                        MoveOpportunity window, bool can_call) {
    return analyze(view, legal, window, can_call).best_move();
}

LookaheadResult LookaheadPolicy::analyze(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                                         MoveOpportunity window, bool can_call) {
    const auto result = search_move(view, legal, window, can_call);
    // The game asks for a call right after the move on the observer's turn.
    opening_.reset();
    if (config_.call_samples > 0 && can_call && window == MoveOpportunity::Turn && view.get_turn() == 0) {
        opening_ = legal[result.best_move()];
        opening_history_ = view.get_history().size();
    }
    return result;
}

LookaheadResult LookaheadPolicy::search_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                                             MoveOpportunity window, bool can_call) {
    const auto first = ScoringPolicy::choose_move(view, legal, window, can_call);
    LookaheadResult result{first, {}, first};
    if (!is_search_position(view, legal, window, first, config_)) return result;
    const auto drawn = draw_allocations(view, config_.samples, config_, model());
    if (drawn.hands.empty()) return result;

    const auto hand = view.get_cards_in_Location(P0Hand);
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
        if (candidates.size() >= config_.candidates) break;
    }
    const auto finish = std::find_if(order.begin(), order.end(), [&](std::size_t i) {
        return (legal[i].cards & CARD_BITS_MASK) == hand;
    });
    if (finish != order.end()) add(*finish);
    if (!legal.back().cards) add(legal.size() - 1);

    // Each worker plays whole allocations with its own bots.
    const auto* continuation = rollout_model(model());
    std::vector<std::vector<int>> margins(drawn.hands.size(), std::vector<int>(candidates.size()));
    spread(drawn.hands.size(), config_.threads, [&](std::size_t first_sample, std::size_t step) {
        std::array<RolloutPolicy, 4> bots{RolloutPolicy(continuation), RolloutPolicy(continuation),
                                          RolloutPolicy(continuation), RolloutPolicy(continuation)};
        for (std::size_t s = first_sample; s < drawn.hands.size(); s += step) {
            const Game position(view, drawn.hands[s]);
            for (std::size_t i = 0; i < candidates.size(); ++i)
                margins[s][i] = rollout(position, bots, legal[candidates[i]]);
        }
    });
    // candidates[0] is the network's move.
    const auto verdict = compare(margins, drawn.counts, config_.confidence);
    result.forecasts.reserve(candidates.size());
    for (std::size_t i = 0; i < candidates.size(); ++i) result.forecasts.push_back({candidates[i], verdict.means[i]});
    result.choice = candidates[verdict.best];
    result.effective_samples = verdict.effective;
    return result;
}

bool LookaheadPolicy::call_peyman(const GameKnowlege& view, CallWindow window) {
    const auto opening = opening_;
    opening_.reset();
    last_call_.reset();
    if (!opening || window != CallWindow::BeforeAction || view.get_turn() != 0 ||
        view.get_history().size() != opening_history_)
        return ScoringPolicy::call_peyman(view, window);
    last_call_ = analyze_call(view, *opening);
    return last_call_->call;
}

CallForecast LookaheadPolicy::analyze_call(const GameKnowlege& view, const MoveInfo& opening) {
    const bool direct = ScoringPolicy::call_peyman(view, CallWindow::BeforeAction);
    CallForecast forecast{direct, direct, 0, 0, 0};
    if (config_.call_samples <= 0 || view.get_turn() != 0 || view.get_first_finisher() >= 0) return forecast;
    const auto drawn = draw_allocations(view, config_.call_samples, config_, model());
    if (drawn.hands.empty()) return forecast;
    // Option 0 is the network's decision, option 1 the other one, both before the same opening move.
    const auto* continuation = rollout_model(model());
    std::vector<std::vector<int>> margins(drawn.hands.size(), std::vector<int>(2));
    spread(drawn.hands.size(), config_.threads, [&](std::size_t first_sample, std::size_t step) {
        std::array<RolloutPolicy, 4> bots{RolloutPolicy(continuation), RolloutPolicy(continuation),
                                          RolloutPolicy(continuation), RolloutPolicy(continuation)};
        for (std::size_t s = first_sample; s < drawn.hands.size(); s += step) {
            const Game position(view, drawn.hands[s]);
            margins[s][0] = rollout(position, bots, opening, direct);
            margins[s][1] = rollout(position, bots, opening, !direct);
        }
    });
    const auto verdict = compare(margins, drawn.counts, config_.confidence);
    forecast.call = verdict.best == 1 ? !direct : direct;
    forecast.call_margin = verdict.means[direct ? 0 : 1];
    forecast.skip_margin = verdict.means[direct ? 1 : 0];
    forecast.effective_samples = verdict.effective;
    return forecast;
}
} // namespace toranj_ai

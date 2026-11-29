#include "game.h"
#include "lookahead_policy.h"
#include "cards.h"

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <fstream>
#include <future>
#include <iostream>
#include <numeric>
#include <string>
#include <thread>

namespace {
using namespace toranj_ai;
struct Policy {
    bool classic = false;
    const MoveModel* model = nullptr;
};
struct LoadedPolicy {
    std::optional<MoveModel> network;
    Policy policy;
    explicit LoadedPolicy(const std::string& name) {
        policy.classic = name == "classic";
        if (!policy.classic && name != "guide")
            policy.model = &network.emplace(std::filesystem::u8path(name));
    }
};

bool mirror_deal(std::uint32_t seed) { return (seed / 2) % 4 < 2; }

template <class F> void parallel(unsigned count, unsigned workers, F work) {
    std::atomic<unsigned> next{0};
    std::vector<std::future<void>> tasks;
    for (unsigned w = 0; w < std::min(workers, count); ++w) {
        tasks.emplace_back(std::async(std::launch::async, [&] {
            for (unsigned i = next++; i < count; i = next++)
                work(i);
        }));
    }
    for (auto& task : tasks)
        task.get();
}

struct Decision {
    int seat;
    DecisionKind kind;
    std::size_t choice;
};
enum class SampleSource { Rollout, Lookahead, YarExchange };
struct Comparison {
    std::size_t time, other;
    int seat;
    DecisionKind kind;
    State state;
    Action first, second;
    float target = 0;
    SampleSource source = SampleSource::Rollout;
};

struct SearchPosition {
    GameKnowlege view;
    std::vector<MoveInfo> legal;
    std::size_t time;
    int seat;
};

class Deal;
class Seat final : public ScoringPolicy {
public:
    Seat(Deal& deal, int id, Policy policy) : ScoringPolicy(policy.model), owner(deal), id(id), policy(policy) {}
    std::size_t choose_move(const GameKnowlege&, const std::vector<MoveInfo>&, MoveOpportunity, bool) override;
    std::size_t choose_option(const GameKnowlege&, DecisionKind, const std::vector<int>&, const Gifts&) override;
    Deal& owner;
    int id;
    Policy policy;
};

class Deal {
public:
    Deal(std::uint32_t seed, unsigned branches, Policy model, bool joint, bool teach,
         const Policy* sparring)
        : seed(seed), branches(branches), joint_samples(joint), lookahead_examples(teach), sparring(sparring),
          rng(seed ^ 0xa17175b3u),
          seats{Seat(*this, 0, team(model, 0)), Seat(*this, 1, team(model, 1)),
                Seat(*this, 2, team(model, 0)), Seat(*this, 3, team(model, 1))} {}

    std::vector<Comparison> collect() {
        const auto reference = play();
        std::vector<Comparison> rows;
        const auto reserve = [&](Comparison row) {
            for (auto& pool : pools)
                pool.erase(std::remove_if(pool.begin(), pool.end(),
                    [&](const Comparison& other) { return other.time == row.time; }), pool.end());
            rows.push_back(std::move(row));
        };
        if (yar_trade) reserve(std::move(*yar_trade));
        if (endgame && rows.size() < branches) {
            if (auto row = teach_endgame(*endgame)) reserve(std::move(*row));
        }
        // Reserve comparisons for rare decisions. Use vacant slots for other families.
        std::array<int, 9> order{0, 0, 0, 1, 2, 3, 4, 4, 5};
        std::shuffle(order.begin(), order.end(), rng);
        while (rows.size() < branches) {
            const auto start = rows.size();
            for (int family : order) {
                auto& pool = pools[family];
                if (pool.empty()) continue;
                std::swap(pool.back(), pool[random(static_cast<unsigned>(pool.size()))]);
                rows.push_back(std::move(pool.back()));
                pool.pop_back();
                if (rows.size() == branches) break;
            }
            if (start == rows.size()) break;
        }
        for (auto& row : rows) {
            if (row.source == SampleSource::Lookahead) continue;
            branch = &row;
            const auto alternative = play();
            if (time <= row.time) throw std::logic_error("Replay ended before the selected decision");
            const int t = row.seat % 2;
            row.target = ((reference[t] - reference[1-t]) - (alternative[t] - alternative[1-t])) / 100.f;
        }
        return rows;
    }

    void observe_endgame(const Seat& seat, const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                         MoveOpportunity window, std::size_t choice) {
        if (lookahead_examples && !branch && LookaheadPolicy::is_search_position(view, legal, window, choice) &&
            random(++eligible_endgames) == 0) {
            endgame = SearchPosition{view, legal, time - 1, seat.id};
        }
    }

    void observe_exchange(const Seat& seat, const GameKnowlege& view, DecisionKind kind,
                          const std::vector<int>& options, std::size_t choice) {
        if (!lookahead_examples || branch || kind < DecisionKind::GivePrevious || kind > DecisionKind::GiveNext)
            return;
        const int recipient = 3 - (static_cast<int>(kind) - static_cast<int>(DecisionKind::GivePrevious));
        if (!view.get_grand_peyman()[recipient]) return;
        const auto dog = std::find(options.begin(), options.end(), static_cast<int>(Cards::Dog));
        if (dog == options.end() || random(++eligible_yar_trades) != 0) return;

        auto other = static_cast<std::size_t>(dog - options.begin());
        const auto& scores = seat.scores();
        if (other == choice) {
            other = choice == 0 ? 1 : 0;
            for (std::size_t i = 0; i < options.size(); ++i)
                if (i != choice && scores[i] > scores[other]) other = i;
        }
        const auto& actions = seat.actions();
        yar_trade = Comparison{time - 1, other, seat.id, kind, seat.state(), actions[choice], actions[other],
                               0, SampleSource::YarExchange};
    }

    template<class Choose>
    std::size_t decide(Seat& seat, DecisionKind kind, std::size_t count, Choose choose) {
        const auto position = time++;
        if (branch && position <= branch->time) {
            const auto& prior = prefix.at(position);
            if (prior.seat != seat.id || prior.kind != kind || prior.choice >= count)
                throw std::logic_error("Replay diverged before decision");
            if (position < branch->time) return prior.choice;
            choose(true);
            if (branch->kind != kind || branch->seat != seat.id || seat.state() != branch->state ||
                seat.actions().at(prior.choice) != branch->first || seat.actions().at(branch->other) != branch->second)
                throw std::logic_error("Replay decision mismatch");
            return branch->other;
        }
        const bool record = !branch && !seat.policy.classic && count > 1 &&
                            (!sparring || learner_team(seat.id % 2)) &&
                            (joint_samples || kind <= DecisionKind::Interrupt);
        const auto choice = choose(record);
        if (!branch) {
            prefix.push_back({seat.id, kind, choice});
            if (record) consider(seat, kind, choice);
        }
        return choice;
    }

private:
    std::optional<Comparison> teach_endgame(const SearchPosition& position) {
        LookaheadPolicy teacher(seats[position.seat].policy.model);
        const auto result = teacher.analyze(position.view, position.legal, MoveOpportunity::Turn, false);
        if (result.forecasts.size() < 2) return std::nullopt;
        const auto best = std::max_element(result.forecasts.begin(), result.forecasts.end(),
            [](const MoveForecast& a, const MoveForecast& b) { return a.margin < b.margin; });
        const MoveForecast* alternative = &result.forecasts.front();
        if (best->index == result.direct_move) {
            alternative = nullptr;
            for (const auto& move : result.forecasts)
                if (move.margin < best->margin && (!alternative || move.margin > alternative->margin))
                    alternative = &move;
        }
        if (!alternative) return std::nullopt;
        const auto& actions = teacher.actions();
        if (actions[best->index] == actions[alternative->index]) return std::nullopt;
        return Comparison{position.time, alternative->index, position.seat, DecisionKind::Play,
                          teacher.state(), actions[best->index], actions[alternative->index],
                          static_cast<float>((best->margin - alternative->margin) / 100.),
                          SampleSource::Lookahead};
    }

    Policy team(Policy model, int parity) const {
        if (learner_team(parity)) return model;
        if (sparring) return *sparring;
        return {(seed / 2) % 4 == 3, nullptr};
    }
    bool learner_team(int parity) const { return mirror_deal(seed) || parity == static_cast<int>(seed % 2); }
    Standings play() {
        Game game(seed);
        for (int i = 0; i < 4; ++i) {
            const auto model = seats[i].policy.model;
            if (joint_samples || (model && model->joint())) game.set_controller(i, &seats[i]);
            else game.set_move_policy(i, &seats[i]);
        }
        time = 0;
        game.play_round();
        return game.get_knowledge().get_standings();
    }
    unsigned random(unsigned bound) { return std::uniform_int_distribution<unsigned>(0, bound - 1)(rng); }
    void consider(const Seat& seat, DecisionKind kind, std::size_t first) {
        static constexpr int families[] = {0, 1, 2, 3, 3, 4, 4, 4, 5};
        const int family = joint_samples ? families[static_cast<int>(kind)] : 0;
        auto& pool = pools[family];
        const auto seen = ++eligible[family];
        const auto index = seen <= branches ? seen - 1 : random(seen);
        if (index >= branches) return;
        const auto& actions = seat.actions();
        const auto& scores = seat.scores();
        std::vector<std::size_t> others;
        for (std::size_t i = 0; i < actions.size(); ++i)
            if (actions[i] != actions[first]) others.push_back(i);
        if (others.empty()) return;
        auto challenger = [&] { return others[random(static_cast<unsigned>(others.size()))]; };
        auto other = challenger();
        const auto mode = random(4);
        if (mode < 2) {
            for (int k = 0; k < 5; ++k) {
                auto j = challenger();
                if (scores[j] > scores[other]) other = j;
            }
        } else if (mode == 2 && kind <= DecisionKind::Interrupt && actions.back()[IsPass] && !actions[first][IsPass]) {
            other = actions.size() - 1;
        }
        Comparison item{time - 1, other, seat.id, kind, seat.state(), actions[first], actions[other]};
        if (index < pool.size()) pool[index] = std::move(item);
        else pool.push_back(std::move(item));
    }
    std::uint32_t seed;
    unsigned branches;
    bool joint_samples, lookahead_examples;
    const Policy* sparring;
    std::mt19937 rng;
    std::array<Seat, 4> seats;
    std::size_t time = 0;
    const Comparison* branch = nullptr;
    std::vector<Decision> prefix;
    unsigned eligible_endgames = 0, eligible_yar_trades = 0;
    std::optional<SearchPosition> endgame;
    std::optional<Comparison> yar_trade;
    std::array<unsigned, 6> eligible{};
    std::array<std::vector<Comparison>, 6> pools;
};

std::size_t Seat::choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                              MoveOpportunity window, bool) {
    auto kind = window == MoveOpportunity::Turn ? DecisionKind::Play : DecisionKind::Interrupt;
    return owner.decide(*this, kind, legal.size(), [&](bool record) -> std::size_t {
        if (legal.size() == 1) return 0;
        if (policy.classic) return legal.size() - (legal.back().cards ? 1 : 2);
        const auto choice = rank(view, legal, window);
        if (record) owner.observe_endgame(*this, view, legal, window, choice);
        return choice;
    });
}

std::size_t Seat::choose_option(const GameKnowlege& view, DecisionKind kind,
                                const std::vector<int>& options, const Gifts& gifts) {
    return owner.decide(*this, kind, options.size(), [&](bool record) {
        std::size_t choice;
        if (joint()) {
            choice = rank_options(view, kind, options, gifts);
        } else {
            if (record) rank_options(view, kind, options, gifts);
            choice = classic_option(view, kind);
        }
        if (record) owner.observe_exchange(*this, view, kind, options, choice);
        return choice;
    });
}

struct Options {
    unsigned deals = 256, threads = std::max(1u, std::min(8u, std::thread::hardware_concurrency()));
    unsigned branches = 6, seed = 1, limit = 0;
    bool timing = false, joint = false, lookahead = false;
    std::string model = "guide", opponent = "classic", output, sparring;
};

unsigned number(const std::string& s) {
    unsigned n = 0;
    const auto parsed = std::from_chars(s.data(), s.data() + s.size(), n);
    if (parsed.ec != std::errc{} || parsed.ptr != s.data() + s.size())
        throw std::invalid_argument("Invalid number: " + s);
    return n;
}
Options options(int argc, char** argv, bool sampling) {
    Options o;
    for (int i = 2; i < argc; ++i) {
        const std::string key = argv[i];
        if (key == "--joint" && sampling) {
            o.joint = true;
            continue;
        }
        if (key == "--timing" && !sampling) {
            o.timing = true;
            continue;
        }
        if (key == "--lookahead") {
            o.lookahead = true;
            continue;
        }
        if (++i == argc)
            throw std::invalid_argument("Missing value for " + key);
        const std::string val = argv[i];
        if (key == "--model")
            o.model = val;
        else if (key == "--deals")
            o.deals = number(val);
        else if (key == "--seed")
            o.seed = number(val);
        else if (key == "--threads")
            o.threads = number(val);
        else if (key == "--branches" && sampling)
            o.branches = number(val);
        else if (key == "--output" && sampling)
            o.output = val;
        else if (key == "--opponent" && !sampling)
            o.opponent = val;
        else if (key == "--sparring" && sampling && !val.empty())
            o.sparring = val;
        else if (key == "--limit" && !sampling)
            o.limit = number(val);
        else
            throw std::invalid_argument("Unknown option: " + key);
    }
    if (!o.deals || !o.threads || o.threads > 256 || !o.branches || o.branches > 256 || o.limit > 1000000 ||
        o.deals - 1 > UINT32_MAX - o.seed)
        throw std::invalid_argument("Invalid deal range, thread count, branch count, or point limit");
    if (sampling && (o.output.empty() || o.model == "classic"))
        throw std::invalid_argument("Sampling needs --output and a scoring policy");
    if (o.sparring == "classic" || o.sparring == "guide")
        throw std::invalid_argument("Sparring needs a model checkpoint file");
    if (o.lookahead && o.model == "classic")
        throw std::invalid_argument("Lookahead needs a trained model or the guide");
    return o;
}

void sample(const Options& o) {
    LoadedPolicy agent(o.model);
    std::optional<LoadedPolicy> sparring;
    if (!o.sparring.empty()) sparring.emplace(o.sparring);
    const Policy* rival = sparring ? &sparring->policy : nullptr;
    std::ofstream out(std::filesystem::u8path(o.output), std::ios::binary);
    if (!out)
        throw std::runtime_error("Cannot create sample file");
    out.exceptions(std::ios::badbit | std::ios::failbit);
    out.write(o.joint ? "TICHUD02" : "TICHUD01", 8);
    const std::uint32_t action_size = o.joint ? static_cast<int>(ActionSize) : static_cast<int>(MoveActionSize);
    const std::uint32_t dims[] = {state_size, action_size};
    out.write(reinterpret_cast<const char*>(dims), sizeof(dims));
    std::size_t pairs = 0, lookahead_pairs = 0, yar_pairs = 0, sparring_deals = 0;
    std::array<std::size_t, 9> decisions{};
    for (unsigned start = 0; start < o.deals;) {
        const unsigned count = std::min(64u, o.deals - start);
        std::vector<std::vector<Comparison>> batch(count);
        parallel(count, o.threads, [&](unsigned i) {
            batch[i] = Deal(o.seed + start + i, o.branches, agent.policy, o.joint, o.lookahead, rival).collect();
        });
        for (unsigned i = 0; i < count; ++i) {
            const std::uint32_t seed = o.seed + start + i;
            if (rival && !mirror_deal(seed)) ++sparring_deals;
            for (const auto& row : batch[i]) {
                out.write(reinterpret_cast<const char*>(&seed), sizeof(seed));
                out.write(reinterpret_cast<const char*>(row.state.data()), sizeof(State));
                out.write(reinterpret_cast<const char*>(row.first.data()), action_size * sizeof(float));
                out.write(reinterpret_cast<const char*>(row.second.data()), action_size * sizeof(float));
                out.write(reinterpret_cast<const char*>(&row.target), sizeof(float));
                ++decisions[static_cast<int>(row.kind)];
                lookahead_pairs += row.source == SampleSource::Lookahead;
                yar_pairs += row.source == SampleSource::YarExchange;
                ++pairs;
            }
        }
        start += count;
    }
    out.close();
    std::cout << "{\"deals\":" << o.deals << ",\"pairs\":" << pairs;
    if (rival) std::cout << ",\"sparring_deals\":" << sparring_deals;
    if (o.lookahead)
        std::cout << ",\"lookahead_pairs\":" << lookahead_pairs << ",\"yar_pairs\":" << yar_pairs;
    if (o.joint) {
        static constexpr const char* names[] = {"play", "bomb", "grand", "early_peyman", "late_peyman",
                                                "give_previous", "give_partner", "give_next", "wish"};
        std::cout << ",\"decisions\":{";
        for (std::size_t i = 0; i < decisions.size(); ++i)
            std::cout << (i ? ",\"" : "\"") << names[i] << "\":" << decisions[i];
        std::cout << "}";
    }
    std::cout << "}\n";
}

struct Timing {
    std::vector<double> milliseconds;
    std::uint64_t actions = 0;
};

class MeasuredPolicy : public LookaheadPolicy {
public:
    MeasuredPolicy(Policy policy, Timing* timing, bool lookahead)
        : LookaheadPolicy(policy.model), timing_(timing), lookahead_(lookahead) {}
    std::size_t choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                            MoveOpportunity window, bool can_call) override {
        const auto choose = [&] {
            return lookahead_ ? LookaheadPolicy::choose_move(view, legal, window, can_call)
                              : ScoringPolicy::choose_move(view, legal, window, can_call);
        };
        if (!timing_ || legal.size() == 1) return choose();
        const auto start = std::chrono::steady_clock::now();
        const auto choice = choose();
        timing_->milliseconds.push_back(
            std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        timing_->actions += legal.size();
        return choice;
    }

private:
    Timing* timing_;
    bool lookahead_;
};

int margin(std::uint32_t seed, int parity, Policy a, Policy b, unsigned limit, Timing* timing, bool lookahead) {
    Game game(seed);
    const auto seat = [&](int id) {
        return id % 2 == parity ? MeasuredPolicy(a, timing, lookahead) : MeasuredPolicy(b, nullptr, false);
    };
    std::array<MeasuredPolicy, 4> seats = {seat(0), seat(1), seat(2), seat(3)};
    for (int i = 0; i < 4; ++i) {
        const auto policy = i % 2 == parity ? a : b;
        if ((i % 2 == parity && lookahead) || (policy.model && policy.model->joint()))
            game.set_controller(i, &seats[i]);
        else if (!policy.classic) game.set_move_policy(i, &seats[i]);
    }
    if (limit)
        game.play_to(static_cast<int>(limit));
    else
        game.play_round();
    const auto points = game.get_knowledge().get_standings();
    return points[parity] - points[1 - parity];
}

void evaluate(const Options& o) {
    LoadedPolicy a(o.model), b(o.opponent);
    std::vector<std::array<int, 2>> results(o.deals);
    std::vector<Timing> times(o.timing ? o.deals : 0);
    parallel(o.deals, o.threads, [&](unsigned i) {
        for (int p = 0; p < 2; ++p)
            results[i][p] =
                margin(o.seed + i, p, a.policy, b.policy, o.limit, o.timing ? &times[i] : nullptr, o.lookahead);
    });
    unsigned wins = 0, ties = 0;
    double sum = 0, squares = 0, win_squares = 0;
    for (const auto& r : results) {
        const double point = (r[0] + r[1]) * .5;
        double pair_win = 0;
        for (int m : r) {
            wins += m > 0;
            ties += m == 0;
            pair_win += m > 0 ? .5 : m == 0 ? .25 : 0.;
        }
        sum += point;
        squares += point * point;
        win_squares += pair_win * pair_win;
    }
    const double n = o.deals, mean = sum / n, rate = (wins + .5 * ties) / (2 * n);
    const auto interval = [n](double squares, double avg) {
        return n > 1 ? 1.96 * std::sqrt(std::max(0., squares / n - avg * avg) / (n - 1)) : 0.;
    };
    std::cout << "{\"deals\":" << o.deals << ",\"games\":" << 2ull * o.deals << ",\"wins\":" << wins
              << ",\"ties\":" << ties << ",\"win_rate\":" << rate << ",\"win_ci95\":";
    if (n < 2)
        std::cout << "null";
    else if (rate == 0. || rate == 1.)
        std::cout << 1. - std::pow(.025, 1. / n);
    else
        std::cout << interval(win_squares, rate);
    std::cout << ",\"mean_margin\":" << mean << ",\"margin_ci95\":";
    if (n < 2)
        std::cout << "null";
    else
        std::cout << interval(squares, mean);
    if (o.timing && !a.policy.classic) {
        Timing all;
        for (const auto& t : times) {
            all.actions += t.actions;
            all.milliseconds.insert(all.milliseconds.end(), t.milliseconds.begin(), t.milliseconds.end());
        }
        auto& ms = all.milliseconds;
        if (!ms.empty()) {
            std::sort(ms.begin(), ms.end());
            std::cout << ",\"decisions_timed\":" << ms.size()
                      << ",\"mean_candidates\":" << static_cast<double>(all.actions) / ms.size()
                      << ",\"mean_move_ms\":" << std::accumulate(ms.begin(), ms.end(), 0.) / ms.size()
                      << ",\"p95_move_ms\":" << ms[static_cast<std::size_t>(std::ceil(.95 * ms.size())) - 1];
        }
    }
    std::cout << "}\n";
}
} // namespace

int main(int argc, char** argv) {
    try {
        const std::string cmd = argc > 1 ? argv[1] : "";
        if (cmd == "sample")
            sample(options(argc, argv, true));
        else if (cmd == "evaluate")
            evaluate(options(argc, argv, false));
        else {
            std::cerr << "ToranjAI sample --model guide|FILE --output FILE [--joint --lookahead --deals N --branches N --seed N "
                         "--threads N --sparring FILE]\n"
                         "ToranjAI evaluate --model FILE|guide|classic --opponent FILE|guide|classic [--deals "
                         "N --seed N --limit POINTS --threads N --timing --lookahead]\n";
            return cmd == "--help" ? 0 : 1;
        }
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

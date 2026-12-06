#pragma once

#include "move_model.h"

#include <optional>

namespace toranj_ai {
struct MoveForecast {
    std::size_t index;
    double margin;
};

struct LookaheadResult {
    std::size_t direct_move;
    std::vector<MoveForecast> forecasts;
    // The move the search settled on: the network's move unless another one beat it convincingly.
    std::size_t choice;
    // How many equally weighted allocations the weighted ones are worth. 0 when the turn was not searched.
    double effective_samples = 0;
    std::size_t best_move() const { return choice; }
};

// Which turns the lookahead searches and how widely. The defaults are the table's original endgame search.
struct SearchConfig {
    // Search once at most `cards` cards remain in all hands and some hand holds at most `short_hand`.
    // Turns where the network passes up a legal finish are always searched.
    int cards = 20, short_hand = 3;
    // Hidden-card allocations to play out, and network moves to compare besides finishing and passing.
    int samples = 8;
    std::size_t candidates = 3;
    // Another move replaces the network's only when its mean gain over the network's move, across the same
    // allocations, exceeds this many standard errors. 0 takes the best mean. A single possible allocation
    // has no sampling error, so its best result always counts.
    double confidence = 0;
    // Worker threads for the rollouts of one decision. Results do not depend on it.
    unsigned threads = 1;
    // With belief, allocations count by how well each explains the other seats' plays, passes and bombs this
    // round. With a pool of 1 every drawn allocation is played out with that weight. A larger pool draws `pool`
    // times as many and keeps `samples` of them in proportion to their weight. The network judges each
    // earlier choice at `temperature`, in its score units of 100 points per round. Every option keeps at
    // least `floor` of a uniform share, so unusual play lowers an allocation's weight without ruling it out.
    bool belief = false;
    int pool = 4;
    double temperature = .5, floor = .05;
    // A Peymān call on the observer's own turn, after its move is chosen, is played out on this many
    // allocations with and without the call. The other decision replaces the network's at `confidence`
    // standard errors. 0 leaves calls to the network.
    int call_samples = 0;
};

// What the search found for a Peymān call on the observer's turn.
struct CallForecast {
    bool direct_call;   // the network's decision
    bool call;          // the decision after the search
    double call_margin, skip_margin;
    double effective_samples;
};

// The table's search: every turn with a choice, 64 allocations, 4 network moves plus finishing and passing,
// and a move replaces the network's only at two standard errors. A Peymān call before the first card is played
// out on 64 allocations as well. Over 1,024 duplicate deals each, 32 allocations beat 16 by 9.8 +/- 5.2 points
// per round, 64 beat 32 by 6.2 +/- 5.0, and the call search added 4.2 +/- 3.4. Rollouts use every core.
SearchConfig table_search();

class LookaheadPolicy : public ScoringPolicy {
public:
    explicit LookaheadPolicy(const MoveModel* model = nullptr, SearchConfig config = {})
        : ScoringPolicy(model), config_(config) {}
    std::size_t choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                            MoveOpportunity window, bool can_call_peyman) override;
    LookaheadResult analyze(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                            MoveOpportunity window, bool can_call_peyman);
    // Searches the call before the move chosen last on this turn, if calls are searched. Otherwise the
    // network decides as usual.
    bool call_peyman(const GameKnowlege& view, CallWindow window) override;
    // Plays out calling and not calling before `opening` on the observer's turn.
    CallForecast analyze_call(const GameKnowlege& view, const MoveInfo& opening);
    static bool is_search_position(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                                   MoveOpportunity window, std::size_t direct_move, const SearchConfig& config = {});
    const SearchConfig& search() const { return config_; }
    // What the last call_peyman found, if it searched.
    const std::optional<CallForecast>& last_call() const { return last_call_; }

private:
    LookaheadResult search_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                                MoveOpportunity window, bool can_call_peyman);
    SearchConfig config_;
    // The move chosen on the observer's turn while a call was still possible, and the history length then.
    std::optional<MoveInfo> opening_;
    std::size_t opening_history_ = 0;
    std::optional<CallForecast> last_call_;
};
} // namespace toranj_ai

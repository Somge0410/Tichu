#pragma once

#include "move_model.h"

namespace toranj_ai {
struct MoveForecast {
    std::size_t index;
    double margin;
};

struct LookaheadResult {
    std::size_t direct_move;
    std::vector<MoveForecast> forecasts;
    std::size_t best_move() const;
};

class LookaheadPolicy : public ScoringPolicy {
public:
    using ScoringPolicy::ScoringPolicy;
    std::size_t choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                            MoveOpportunity window, bool can_call_peyman) override;
    LookaheadResult analyze(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                            MoveOpportunity window, bool can_call_peyman);
    static bool is_search_position(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                                   MoveOpportunity window, std::size_t direct_move);
};
} // namespace toranj_ai

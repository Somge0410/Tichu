#pragma once

#include "move_model.h"

namespace tichu_ai {
class LookaheadPolicy : public ScoringPolicy {
public:
    using ScoringPolicy::ScoringPolicy;
    std::size_t choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                            MoveOpportunity window, bool can_call_tichu) override;
    Gifts choose_exchange(const GameKnowlege& view) override;
};
} // namespace tichu_ai

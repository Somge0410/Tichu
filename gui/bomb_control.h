#pragma once

#include "types.h"
#include <vector>

namespace table {
class BombControl {
public:
    void set_hand(CardStack hand);
    void played(CardStack cards);
    bool holds_bomb() const { return !held_.empty(); }
    bool available(const MoveInfo& face) const;
    bool requested() const { return requested_; }
    void toggle() { requested_ = !requested_; }
    void cancel() { requested_ = false; }
    std::vector<std::size_t> take_request(const std::vector<MoveInfo>& legal);

private:
    std::vector<MoveInfo> held_;
    bool requested_ = false;
};
} // namespace table

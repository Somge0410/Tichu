#include "bomb_control.h"
#include "move_generation.h"
#include <algorithm>
#include <utility>

namespace table {
void BombControl::set_hand(CardStack hand) {
    cancel();
    held_.clear();
    generate_Bombs(hand, held_);
}

void BombControl::played(CardStack cards) {
    held_.erase(std::remove_if(held_.begin(), held_.end(),
        [cards](const MoveInfo& bomb) { return (bomb.cards & cards) != 0; }), held_.end());
    if (held_.empty()) cancel();
}

bool BombControl::available(const MoveInfo& face) const {
    return std::any_of(held_.begin(), held_.end(),
                       [&](const MoveInfo& bomb) { return !face.length || beats(bomb, face); });
}

std::vector<std::size_t> BombControl::take_request(const std::vector<MoveInfo>& legal) {
    std::vector<std::size_t> choices;
    if (std::exchange(requested_, false)) {
        for (std::size_t i = 0; i < legal.size(); ++i)
            if (legal[i].type == Bomb) choices.push_back(i);
    }
    return choices;
}
} // namespace table

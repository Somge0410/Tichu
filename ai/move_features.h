#pragma once

#include "player_controller.h"

#include <array>
#include <cstdint>
#include <vector>

namespace toranj_ai {
// The ordering is part of the on-disk model and sample formats. New inputs only ever follow the old ones,
// so earlier checkpoints load with zero weights on them and keep their exact scores.
constexpr int legacy_state_size = 56 * 6 + 4 * 4 + 8 + 4 + 5 + 4 * 3;
// Points banked by each relative seat, then every card each relative seat has played this round.
constexpr int BankPoints = legacy_state_size, PlayedCards = BankPoints + 4;
constexpr int state_size = PlayedCards + 4 * 56;
enum ActionField {
    Type = 56,
    Length = Type + 8,
    Rank,
    PhoenixRank,
    Points,
    Remaining,
    Groups,
    GroupsSaved,
    Finished,
    OneGroup,
    HigherOutside,
    SingletonRanks,
    PairRanks,
    TripleRanks,
    BombRanks,
    HasDog,
    HasPhoenix,
    HasDragon,
    HighCards,
    SinglesRun,
    FlushRun,
    IsPass,
    PartnerHolds,
    TakePartner,
    StopOpponent,
    BreakBomb,
    PassPartner,
    Lead,
    Control,
    Guide,
    MoveActionSize
};
// New decision features follow the original move encoding on disk.
enum StrategyField {
    StrategyKind = MoveActionSize,        // Seven actions from Grand through Wish.
    Declare = StrategyKind + 7,
    ChoiceRank,
    RankFlags,                           // Dog, Phoenix, Mahjong, ranks 2..A, Dragon.
    CopiesHeld = RankFlags + 17,
    CopiesNext,
    CopiesPartner,
    CopiesPrevious,
    CopiesUnknown,
    HandControls,
    RemainingGroups,
    GroupsBroken,
    LosesBomb,
    StrategyPrior,
    GiftSuit,
    LegacyActionSize = GiftSuit + 4,
    // The Azhdaha trick goes to the candidate recipient. The gift has no prior: the network learns it.
    DragonGift = LegacyActionSize,
    RecipientCards,
    RecipientOut,
    RecipientPeyman,
    RecipientGrand,
    RecipientBank,
    RecipientPartnerOut,
    // Exchange gifts crossed with the recipient's declarations, which a linear fit can weigh directly.
    DogToCaller,
    DogToCallersPartner,
    PowerToCaller,
    PowerToCallersPartner,
    ActionSize
};
enum class DecisionKind { Play, Interrupt, Grand, EarlyPeyman, LatePeyman, GivePrevious, GivePartner, GiveNext, Wish,
                          Dragon };
using Gifts = std::array<CardStack, 3>;
using State = std::array<float, state_size>;
using Action = std::array<float, ActionSize>;

class HandPartitions {
public:
    void prepare(CardStack hand);
    int minimum(CardStack cards);

private:
    int compact(CardStack cards) const;
    int solve(int mask);
    CardStack original_ = 0;
    std::array<int, 56> bits_{};
    std::array<std::vector<int>, 14> by_first_;
    std::vector<std::int8_t> memo_;
};

class MoveFeatures {
public:
    State observe(const GameKnowlege& view, MoveOpportunity window);
    Action encode(const MoveInfo& move);
    State observe_strategy(const GameKnowlege& view, const Gifts& gifts);
    Action strategy(DecisionKind kind, int value);

private:
    HandPartitions partitions_;
    CardStack hand_ = 0, outside_ = 0;
    std::array<int, 4> counts_{};
    MoveInfo face_{};
    int last_ = -1, groups_ = 0;
    bool own_call_ = false, partner_call_ = false, enemy_call_ = false;
    std::array<bool, 4> calls_{}, grands_{};
    std::array<int, 4> banks_{};
    CardLocations known_{};
    CardStack available_ = 0, bomb_cards_ = 0;
    int controls_ = 0, available_groups_ = 0;
};
} // namespace toranj_ai

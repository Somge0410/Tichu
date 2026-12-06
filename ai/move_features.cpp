#include "move_features.h"
#include "move_generation.h"

#include <algorithm>
#include <stdexcept>

namespace toranj_ai {
int HandPartitions::compact(CardStack cards) const {
    int mask = 0;
    while (cards)
        mask |= bits_[pop_lsb(cards)];
    return mask;
}

void HandPartitions::prepare(CardStack hand) {
    if (!memo_.empty() && (hand & ~original_) == 0)
        return;
    if ((hand & ~CARD_BITS_MASK) || popcount(hand) > 14)
        throw std::invalid_argument("Invalid hand");
    original_ = hand;
    int n = 0;
    for (CardStack rest = hand; rest;)
        bits_[pop_lsb(rest)] = 1 << n++;
    memo_.assign(1u << n, -1);
    memo_[0] = 0;
    for (auto& bucket : by_first_)
        bucket.clear();
    for (const auto& move : generate_moves(hand)) {
        const int mask = compact(move.cards & CARD_BITS_MASK);
        if (mask)
            by_first_[lsb(mask)].push_back(mask);
    }
    for (auto& bucket : by_first_) {
        std::sort(bucket.begin(), bucket.end());
        bucket.erase(std::unique(bucket.begin(), bucket.end()), bucket.end());
    }
}

int HandPartitions::solve(int mask) {
    auto& best = memo_[mask];
    if (best >= 0)
        return best;
    best = static_cast<std::int8_t>(popcount(mask));
    for (const int group : by_first_[lsb(mask)]) {
        if (group == mask)
            return best = 1;
        if ((group & mask) == group) {
            best = static_cast<std::int8_t>(std::min<int>(best, 1 + solve(mask ^ group)));
        }
    }
    return best;
}

int HandPartitions::minimum(CardStack cards) {
    if (memo_.empty() || (cards & ~original_))
        throw std::invalid_argument("Cards outside the prepared hand");
    return solve(compact(cards));
}

State MoveFeatures::observe(const GameKnowlege& view, MoveOpportunity window) {
    State out{};
    hand_ = outside_ = 0;
    const auto locations = view.get_card_locations();
    for (int i = 0; i < 56; ++i) {
        const auto loc = locations[i];
        if (loc != Unkown)
            out[6 * i + std::min<int>(loc, 5)] = 1;
        if (loc == P0Hand)
            hand_ |= cardBit(i);
        if (loc == Unkown || (loc >= P1Hand && loc <= P3Hand))
            outside_ |= cardBit(i);
    }
    partitions_.prepare(hand_);
    groups_ = partitions_.minimum(hand_);
    counts_ = view.get_cards_in_hands();
    last_ = view.get_last_player();
    face_ = view.get_table_face();
    const auto calls = view.get_peyman(), grands = view.get_grand_peyman();
    calls_ = calls;
    grands_ = grands;
    own_call_ = calls[0] || grands[0];
    partner_call_ = calls[2] || grands[2];
    enemy_call_ = calls[1] || calls[3] || grands[1] || grands[3];
    int i = 56 * 6;
    for (int seat = 0; seat < 4; ++seat) {
        out[i++] = counts_[seat] / 14.f;
        out[i++] = calls[seat];
        out[i++] = grands[seat];
        out[i++] = view.get_first_finisher() == seat;
    }
    out[i + static_cast<int>(face_.type)] = 1;
    i += 8;
    out[i++] = static_cast<int>(face_.beat_value) / 16.f;
    out[i++] = face_.length / 14.f;
    out[i++] = view.get_wish() ? static_cast<int>(*view.get_wish()) / 14.f : 0;
    out[i++] = view.get_consecutive_passes() / 3.f;
    out[i++] = window == MoveOpportunity::Bomb;
    out[i++] = view.get_points_in_Location(Table) / 100.f;
    out[i++] = (last_ == 2 && face_.length != 0);
    out[i++] = face_.length == 0;
    out[i++] = groups_ / 14.f;
    // Most recent public play/pass for each relative seat within this round.
    unsigned seen = 0;
    const auto& events = view.get_history();
    for (auto e = events.rbegin(); e != events.rend() && seen != 15; ++e) {
        if (std::holds_alternative<RoundStarted>(*e))
            break;
        const auto* moved = std::get_if<CardsMoved>(&*e);
        const auto* pass = std::get_if<Passed>(&*e);
        if (!pass && !(moved && is_card_play(moved->reason)))
            continue;
        const int seat = pass ? pass->player : moved->player;
        if (seen & (1u << seat))
            continue;
        seen |= 1u << seat;
        out[i + seat * 3] = pass != nullptr;
        if (moved) {
            out[i + seat * 3 + 1] = (static_cast<int>(moved->move.type) + 1) / 8.f;
            out[i + seat * 3 + 2] = static_cast<int>(moved->move.beat_value) / 16.f;
        }
    }
    for (int seat = 0; seat < 4; ++seat) {
        banks_[seat] = view.get_points_in_Location(static_cast<Locations>(P0Bank + seat));
        out[BankPoints + seat] = banks_[seat] / 100.f;
    }
    // Every card each seat has played this round shows what it can no longer hold.
    for (auto e = events.rbegin(); e != events.rend(); ++e) {
        if (std::holds_alternative<RoundStarted>(*e))
            break;
        const auto* moved = std::get_if<CardsMoved>(&*e);
        if (!moved || !is_card_play(moved->reason))
            continue;
        for (CardStack bits = moved->move.cards & CARD_BITS_MASK; bits;)
            out[PlayedCards + 56 * moved->player + pop_lsb(bits)] = 1;
    }
    return out;
}

Action MoveFeatures::encode(const MoveInfo& move) {
    Action a{};
    const CardStack cards = move.cards & CARD_BITS_MASK;
    const CardStack rest = hand_ & ~cards;
    for (CardStack bits = cards; bits;)
        a[pop_lsb(bits)] = 1;
    a[Type + static_cast<int>(move.type)] = 1;
    const bool pass = !cards, lead = !face_.length, partner = !lead && last_ == 2;
    const bool own_trick = !lead && (partner || last_ == 0);
    const int left = popcount(rest), groups = partitions_.minimum(rest);
    const int rank = static_cast<int>(move.beat_value);
    const bool phoenix = (cards & cardBit(Cards::Phoenix)) != 0;
    const float played_rank = (phoenix && move.type == Single)
                                  ? static_cast<float>(lead ? 1 : static_cast<int>(face_.beat_value)) + .5f
                                  : static_cast<float>(rank);
    a[Length] = move.length / 14.f;
    a[Rank] = played_rank / 16.f;
    a[PhoenixRank] =
        phoenix ? (move.type == Single ? played_rank : static_cast<float>(move.cards >> 60)) / 16.f : 0;
    a[Points] = get_Points(cards) / 50.f;
    a[Remaining] = left / 14.f;
    a[Groups] = groups / 14.f;
    a[GroupsSaved] = static_cast<float>(groups_ - groups);
    a[Finished] = left == 0;
    a[OneGroup] = groups == 1;
    int run = 0, longest = 0, flush = 0;
    std::array<int, 4> suit_run{};
    int higher = 0;
    for (int r = 2; r <= 14; ++r) {
        const int shift = 3 + 4 * (r - 2);
        const int held = static_cast<int>((rest >> shift) & 15);
        const auto n = popcount(held);
        if (n)
            a[SingletonRanks + n - 1] += .2f;
        if (r >= 13)
            a[HighCards] += n / 8.f;
        if (r > played_rank)
            higher += popcount((outside_ >> shift) & 15);
        if (held != 15 && ((hand_ >> shift) & 15) == 15 && move.type != Bomb)
            a[BreakBomb] = 1;
        run = held ? run + 1 : 0;
        longest = std::max(longest, run);
        for (int s = 0; s < 4; ++s) {
            suit_run[s] = held & (1 << s) ? suit_run[s] + 1 : 0;
            flush = std::max(flush, suit_run[s]);
        }
    }
    a[HigherOutside] = higher / 52.f;
    a[SinglesRun] = longest / 13.f;
    a[FlushRun] = flush / 13.f;
    a[HasDog] = (rest & cardBit(Cards::Dog)) != 0;
    a[HasPhoenix] = (rest & cardBit(Cards::Phoenix)) != 0;
    a[HasDragon] = (rest & cardBit(Cards::Dragon)) != 0;
    a[IsPass] = pass;
    a[PartnerHolds] = partner;
    a[TakePartner] = own_trick && !pass;
    a[PassPartner] = own_trick && pass;
    a[Lead] = lead;
    const bool threat = (counts_[1] > 0 && counts_[1] <= 2) || (counts_[3] > 0 && counts_[3] <= 2);
    a[StopOpponent] = !own_trick && threat && !pass;
    a[Control] = !pass && (move.type == Bomb || cards == cardBit(Cards::Dragon) ||
                           (move.type == Single && higher == 0 && played_rank >= 10));
    // The learner can reweight this hand-planning prior and its component features.
    float guide = .60f * a[GroupsSaved] + .055f * move.length + 2.8f * a[Finished] + .18f * a[OneGroup] -
                  .52f * a[BreakBomb] - .11f * phoenix;
    if (pass)
        guide += own_trick ? .70f : -.32f;
    else {
        guide -= (lead ? .30f : .20f) * a[Rank];
        if (own_trick)
            guide -= (partner_call_ && !own_call_ ? 1.0f : .62f);
        if (threat && !own_trick)
            guide += .28f * a[Rank] + .18f * a[Control];
        if (move.type == Bomb && groups > 1)
            guide -= own_trick ? .52f : .18f;
        if (cards == cardBit(Cards::Dog))
            guide += counts_[2] && (partner_call_ || counts_[2] <= 3) ? .55f : -.18f;
        if (enemy_call_ && !own_trick && !lead)
            guide += .08f * a[Control];
    }
    a[Guide] = guide;
    return a;
}

State MoveFeatures::observe_strategy(const GameKnowlege& view, const Gifts& gifts) {
    State state = observe(view, MoveOpportunity::Turn);
    known_ = view.get_card_locations();
    available_ = hand_;
    for (int slot = 0; slot < 3; ++slot) {
        if (!gifts[slot]) continue;
        const int card = lsb(gifts[slot]);
        const auto recipient = static_cast<Locations>(3 - slot);
        available_ &= ~gifts[slot];
        known_[card] = recipient;
        state[6 * card + P0Hand] = 0;
        state[6 * card + recipient] = 1;
    }
    available_groups_ = partitions_.minimum(available_);
    controls_ = declaration_strength(available_);
    const CardStack normal = available_ & ((cardBit(Cards::Dragon) - 1) & ~CardStack{7});
    const CardStack runs = normal & (normal >> 4) & (normal >> 8) & (normal >> 12) & (normal >> 16);
    bomb_cards_ = runs | (runs << 4) | (runs << 8) | (runs << 12) | (runs << 16);
    return state;
}

Action MoveFeatures::strategy(DecisionKind kind, int value) {
    Action a{};
    if (kind == DecisionKind::Dragon) {
        // value is the relative seat that would receive the trick.
        const int r = value;
        a[DragonGift] = 1;
        a[RecipientCards] = counts_[r] / 14.f;
        a[RecipientOut] = counts_[r] == 0;
        a[RecipientPeyman] = calls_[r];
        a[RecipientGrand] = grands_[r];
        a[RecipientBank] = banks_[r] / 100.f;
        a[RecipientPartnerOut] = counts_[(r + 2) % 4] == 0;
        return a;
    }
    a[StrategyKind + static_cast<int>(kind) - static_cast<int>(DecisionKind::Grand)] = 1;
    if (kind <= DecisionKind::LatePeyman) {
        if (value) {
            a[Declare] = 1;
            a[HandControls] = controls_ / 6.f;
            a[RemainingGroups] = available_groups_ / 14.f;
            const bool grand = kind == DecisionKind::Grand;
            a[StrategyPrior] = .30f * (controls_ - (grand ? 3.5f : 4.5f)) - (partner_call_ ? 1.25f : 0);
        }
        return a;
    }
    const bool wish = kind == DecisionKind::Wish;
    if (wish && value == 0) return a;
    const auto card = static_cast<Cards>(value);
    const int rank = wish ? value : static_cast<int>(get_CardType(card));
    const CardStack same_rank = (rank >= 2 && rank <= 14)
        ? CardStack{15} << (3 + 4 * (rank - 2)) : cardBit(card);
    a[RankFlags + (rank == 16 ? 16 : rank + 1)] = 1;
    a[ChoiceRank] = rank / 16.f;
    a[HandControls] = controls_ / 6.f;
    for (CardStack bits = same_rank; bits;) {
        const auto loc = known_[pop_lsb(bits)];
        if (loc <= P3Hand) a[CopiesHeld + static_cast<int>(loc)] += .25f;
        else if (loc == Unkown) a[CopiesUnknown] += .25f;
    }
    if (wish) {
        // Force a card we actually passed to the next opponent when possible.
        a[StrategyPrior] = .75f * a[CopiesNext] - .5f * a[CopiesPartner] -
                           .18f * a[CopiesHeld] + .06f * a[CopiesUnknown] + .025f * a[ChoiceRank];
        return a;
    }
    if (rank >= 2 && rank <= 14) a[GiftSuit + color(card)] = 1;
    const int groups = partitions_.minimum(available_ ^ cardBit(card));
    a[RemainingGroups] = groups / 14.f;
    a[GroupsBroken] = static_cast<float>(groups - available_groups_);
    a[LosesBomb] = (bomb_cards_ & cardBit(card)) || (rank >= 2 && rank <= 14 && (available_ & same_rank) == same_rank);
    const bool partner = kind == DecisionKind::GivePartner;
    float power = rank / 14.f;
    if (card == Cards::Phoenix || card == Cards::Dragon) power = 1.7f;
    if (card == Cards::Mahjong) power = .78f;
    if (card == Cards::Dog) power = .2f;
    const float give_power = partner ? (own_call_ ? -.35f : partner_call_ ? 1.45f : .75f) : -1.4f;
    a[StrategyPrior] = give_power * power - .45f * a[GroupsBroken] - 1.8f * a[LosesBomb];
    const int r = 3 - (static_cast<int>(kind) - static_cast<int>(DecisionKind::GivePrevious));
    const bool caller = calls_[r] || grands_[r], callers_partner = calls_[(r + 2) % 4] || grands_[(r + 2) % 4];
    a[RecipientPeyman] = calls_[r];
    a[RecipientGrand] = grands_[r];
    a[DogToCaller] = card == Cards::Dog && caller;
    a[DogToCallersPartner] = card == Cards::Dog && callers_partner;
    a[PowerToCaller] = caller ? power : 0.f;
    a[PowerToCallersPartner] = callers_partner ? power : 0.f;
    return a;
}
} // namespace toranj_ai

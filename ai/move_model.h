#pragma once

#include "move_features.h"
#include <filesystem>

namespace tichu_ai {
class MoveModel {
public:
    explicit MoveModel(const std::filesystem::path& file);
    unsigned width() const { return width_; }
    std::size_t layers() const { return 1 + hidden_layers_.size(); }
    std::size_t dense_layers() const;
    bool joint() const { return action_count_ == ActionSize; }
    bool same_weights(const MoveModel& other) const;
    void context(const State& state, std::vector<float>& hidden) const;
    float score(const std::vector<float>& context, const Action& action, std::vector<float>& scratch) const;

private:
    struct HiddenLayer {
        std::vector<float> weights, bias;
        bool identity;
    };
    unsigned width_ = 0, action_count_ = 0;
    std::vector<float> state_weights_, action_weights_, bias_, output_, skip_;
    std::vector<HiddenLayer> hidden_layers_;
};

// One instance per seat or worker. Network weights may be shared read-only.
class ScoringPolicy : public PlayerController {
public:
    explicit ScoringPolicy(const MoveModel* model = nullptr) : model_(model) {}
    std::size_t choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                            MoveOpportunity window, bool can_call_tichu) override;
    std::size_t rank(const GameKnowlege& view, const std::vector<MoveInfo>& legal, MoveOpportunity window);
    bool call_tichu(const GameKnowlege& view, CallWindow window) override;
    Gifts choose_exchange(const GameKnowlege& view) override;
    std::optional<CardType> choose_wish(const GameKnowlege& view) override;
    PlayerID choose_dragon_recipient(const GameKnowlege&) override { return 1; }
    const State& state() const { return state_; }
    const std::vector<Action>& actions() const { return actions_; }
    const std::vector<float>& scores() const { return scores_; }

protected:
    const MoveModel* model() const { return model_; }
    Gifts complete_exchange(const GameKnowlege& view, Gifts gifts, bool protect_partner = false);
    virtual std::size_t choose_option(const GameKnowlege&, DecisionKind, const std::vector<int>&, const Gifts&);
    std::size_t rank_options(const GameKnowlege&, DecisionKind, const std::vector<int>&, const Gifts&);
    static std::size_t classic_option(const GameKnowlege&, DecisionKind);
    bool joint() const { return model_ && model_->joint(); }

private:
    const MoveModel* model_;
    MoveFeatures features_;
    State state_{};
    std::vector<Action> actions_;
    std::vector<float> scores_, context_, scratch_;
};
} // namespace tichu_ai

#include "move_model.h"
#include "cards.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace toranj_ai {
namespace {
void project(const float* input, std::size_t size, const std::vector<float>& weights,
             float* accum, std::size_t width) {
    for (std::size_t i = 0; i < size; ++i) {
        const float value = input[i];
        if (value == 0)
            continue;
        const float* row = weights.data() + i * width;
        for (std::size_t h = 0; h < width; ++h)
            accum[h] += value * row[h];
    }
}

bool is_identity(const std::vector<float>& weights, const std::vector<float>& bias) {
    for (std::size_t i = 0; i < bias.size(); ++i) {
        if (bias[i] != 0.f) return false;
        for (std::size_t j = 0; j < bias.size(); ++j)
            if (weights[i * bias.size() + j] != (i == j ? 1.f : 0.f)) return false;
    }
    return true;
}
} // namespace

MoveModel::MoveModel(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file)
        throw std::runtime_error("Cannot open move model: " + path.u8string());
    char magic[8]{};
    std::uint32_t sizes[3]{};
    file.read(magic, sizeof(magic));
    file.read(reinterpret_cast<char*>(sizes), sizeof(sizes));
    const std::string format(magic, 8);
    std::uint32_t layers = 1;
    if (format == "TICHUM03")
        file.read(reinterpret_cast<char*>(&layers), sizeof(layers));
    if (!file || !((format == "TICHUM01" && sizes[1] == MoveActionSize) ||
                   (format == "TICHUM02" && sizes[1] == ActionSize) ||
                   (format == "TICHUM03" && (sizes[1] == MoveActionSize || sizes[1] == ActionSize))) ||
        sizes[0] != state_size || layers == 0 ||
        sizes[2] < 1 || sizes[2] > 1024)
        throw std::runtime_error("Incompatible move model: " + path.u8string());
    width_ = sizes[2];
    action_count_ = sizes[1];
    const auto parameters = (state_size + action_count_ + 2) * width_ + action_count_ +
                            std::uint64_t(layers - 1) * width_ * (width_ + 1);
    const auto header_end = file.tellg();
    file.seekg(0, std::ios::end);
    if (file.tellg() - header_end != static_cast<std::streamoff>(parameters * sizeof(float)))
        throw std::runtime_error("Incorrect move model file size: " + path.u8string());
    file.seekg(header_end);
    const auto read = [&](std::vector<float>& values, std::size_t n) {
        values.resize(n);
        file.read(reinterpret_cast<char*>(values.data()), static_cast<std::streamsize>(n * sizeof(float)));
        if (!file || !std::all_of(values.begin(), values.end(), [](float x) { return std::isfinite(x); }))
            throw std::runtime_error("Invalid move model weights: " + path.u8string());
    };
    read(state_weights_, state_size * width_);
    read(action_weights_, action_count_ * width_);
    read(bias_, width_);
    hidden_layers_.resize(layers - 1);
    for (auto& layer : hidden_layers_) {
        read(layer.weights, width_ * width_);
        read(layer.bias, width_);
        layer.identity = is_identity(layer.weights, layer.bias);
    }
    read(output_, width_);
    read(skip_, action_count_);
}

std::size_t MoveModel::dense_layers() const {
    return static_cast<std::size_t>(std::count_if(hidden_layers_.begin(), hidden_layers_.end(),
        [](const HiddenLayer& layer) { return !layer.identity; }));
}

bool MoveModel::same_weights(const MoveModel& other) const {
    return width_ == other.width_ && hidden_layers_.size() == other.hidden_layers_.size() &&
           std::equal(hidden_layers_.begin(), hidden_layers_.end(), other.hidden_layers_.begin(),
                      [](const HiddenLayer& a, const HiddenLayer& b) {
                          return a.weights == b.weights && a.bias == b.bias;
                      }) && state_weights_ == other.state_weights_ &&
           action_weights_ == other.action_weights_ && bias_ == other.bias_ &&
           output_ == other.output_ && skip_ == other.skip_;
}

void MoveModel::context(const State& state, std::vector<float>& hidden) const {
    hidden = bias_;
    project(state.data(), state.size(), state_weights_, hidden.data(), width_);
}

float MoveModel::score(const std::vector<float>& context, const Action& action,
                       std::vector<float>& scratch) const {
    scratch.resize(hidden_layers_.empty() ? width_ : 2 * width_);
    float* current = scratch.data();
    float* next = current + width_;
    std::copy(context.begin(), context.end(), current);
    project(action.data(), action_count_, action_weights_, current, width_);
    for (const auto& layer : hidden_layers_) {
        // ReLU(ReLU(x)) = ReLU(x), so a freshly inserted identity can be skipped.
        if (layer.identity) continue;
        for (unsigned h = 0; h < width_; ++h)
            current[h] = std::max(0.f, current[h]);
        std::copy(layer.bias.begin(), layer.bias.end(), next);
        project(current, width_, layer.weights, next, width_);
        std::swap(current, next);
    }
    float sum = 0;
    for (unsigned h = 0; h < width_; ++h)
        sum += std::max(0.f, current[h]) * output_[h];
    for (std::size_t i = 0; i < action_count_; ++i)
        sum += action[i] * skip_[i];
    return sum;
}

std::size_t ScoringPolicy::rank(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                                MoveOpportunity window) {
    state_ = features_.observe(view, window);
    if (model_)
        model_->context(state_, context_);
    actions_.resize(legal.size());
    scores_.resize(legal.size());
    for (std::size_t i = 0; i < legal.size(); ++i) {
        actions_[i] = features_.encode(legal[i]);
        scores_[i] = model_ ? model_->score(context_, actions_[i], scratch_) : actions_[i][Guide];
    }
    // Going out after our partner finished first secures the 200-point double victory.
    if (joint() && view.get_first_finisher() == 2) {
        const auto counts = view.get_cards_in_hands();
        if (counts[1] && counts[3]) {
            for (std::size_t i = 0; i < actions_.size(); ++i)
                if (actions_[i][Finished]) return i;
        }
    }
    return static_cast<std::size_t>(std::max_element(scores_.begin(), scores_.end()) - scores_.begin());
}

std::size_t ScoringPolicy::choose_move(const GameKnowlege& view, const std::vector<MoveInfo>& legal,
                                       MoveOpportunity window, bool) {
    return legal.size() == 1 ? 0 : rank(view, legal, window);
}

std::size_t ScoringPolicy::rank_options(const GameKnowlege& view, DecisionKind kind,
                                        const std::vector<int>& options, const Gifts& gifts) {
    state_ = features_.observe_strategy(view, gifts);
    if (joint()) model_->context(state_, context_);
    actions_.resize(options.size());
    scores_.resize(options.size());
    for (std::size_t i = 0; i < options.size(); ++i) {
        actions_[i] = features_.strategy(kind, options[i]);
        scores_[i] = joint() ? model_->score(context_, actions_[i], scratch_) : actions_[i][StrategyPrior];
    }
    if (kind <= DecisionKind::LatePeyman && view.get_first_finisher() >= 0) return 0;
    return static_cast<std::size_t>(std::max_element(scores_.begin(), scores_.end()) - scores_.begin());
}

std::size_t ScoringPolicy::classic_option(const GameKnowlege& view, DecisionKind kind) {
    if (kind <= DecisionKind::LatePeyman) {
        const bool grand = kind == DecisionKind::Grand;
        return !view.get_grand_peyman()[2] && (grand || !view.get_peyman()[2]) &&
               declaration_strength(view.get_cards_in_Location(P0Hand)) >= (grand ? 4 : 5);
    }
    return kind == DecisionKind::Wish ? 1 : 0;
}

std::size_t ScoringPolicy::choose_option(const GameKnowlege& view, DecisionKind kind,
                                         const std::vector<int>& options, const Gifts& gifts) {
    return joint() ? rank_options(view, kind, options, gifts) : classic_option(view, kind);
}

bool ScoringPolicy::call_peyman(const GameKnowlege& view, CallWindow window) {
    static const std::vector<int> choices{0, 1};
    const auto kind = window == CallWindow::FirstEight ? DecisionKind::Grand :
                      window == CallWindow::BeforeExchange ? DecisionKind::EarlyPeyman : DecisionKind::LatePeyman;
    return choose_option(view, kind, choices, {}) == 1;
}

Gifts ScoringPolicy::choose_exchange(const GameKnowlege& view) {
    Gifts gifts{};
    auto hand = view.get_cards_in_Location(P0Hand);
    for (int slot = 0; slot < 3; ++slot) {
        std::vector<int> choices;
        for (auto bits = hand; bits;) choices.push_back(pop_lsb(bits));
        const auto kind = static_cast<DecisionKind>(static_cast<int>(DecisionKind::GivePrevious) + slot);
        gifts[slot] = cardBit(choices.at(choose_option(view, kind, choices, gifts)));
        hand ^= gifts[slot];
    }
    return gifts;
}

PlayerID ScoringPolicy::choose_dragon_recipient(const GameKnowlege& view) {
    // A gifted trick stays with its recipient unless they finish last, when it passes to the
    // first finisher. The opponent holding more cards is the likelier one to finish last.
    const auto counts = view.get_cards_in_hands();
    return counts[3] > counts[1] ? 3 : 1;
}

std::optional<CardType> ScoringPolicy::choose_wish(const GameKnowlege& view) {
    static const std::vector<int> choices{0, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
    const int rank = choices.at(choose_option(view, DecisionKind::Wish, choices, {}));
    return rank ? std::optional<CardType>(static_cast<CardType>(rank)) : std::nullopt;
}
} // namespace toranj_ai

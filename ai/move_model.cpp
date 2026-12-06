#include "move_model.h"
#include "cards.h"
#include "move_kernel.h"
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>
#if defined(_M_X64) || defined(__x86_64__)
#define TORANJ_X64 1
#include <immintrin.h>
#if defined(_MSC_VER)
#include <intrin.h>
#endif
#endif

namespace toranj_ai {
namespace kernel {
bool avx2_available() {
#ifdef TORANJ_X64
    static const bool available = [] {
#if defined(_MSC_VER)
        int info[4];
        __cpuid(info, 0);
        if (info[0] < 7) return false;
        __cpuid(info, 1);
        const bool fma = info[2] & (1 << 12), osxsave = info[2] & (1 << 27), avx = info[2] & (1 << 28);
        // The operating system must save the wide registers on context switches.
        if (!fma || !osxsave || !avx || (_xgetbv(0) & 6) != 6) return false;
        __cpuidex(info, 7, 0);
        return (info[1] & (1 << 5)) != 0;
#else
        __builtin_cpu_init();
        return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
#endif
    }();
    return available;
#else
    return false;
#endif
}
} // namespace kernel

namespace {
const bool fast_kernels = kernel::avx2_available();

void project(const float* input, std::size_t size, const std::vector<float>& weights,
             float* accum, std::size_t width) {
    const bool fast = fast_kernels && width % 8 == 0;
    for (std::size_t i = 0; i < size; ++i) {
        const float value = input[i];
        if (value == 0)
            continue;
        const float* row = weights.data() + i * width;
#ifdef TORANJ_X64
        if (fast) {
            kernel::axpy_avx2(value, row, accum, width);
            continue;
        }
#endif
        for (std::size_t h = 0; h < width; ++h)
            accum[h] += value * row[h];
    }
}

// The portable path adds every candidate's inputs in ascending order and skips zeros, as the fast path does.
void dense(const float* input, std::size_t rows, std::size_t width, const std::vector<float>& weights,
           const std::vector<float>& tiled, const std::vector<float>& bias, float* output) {
#ifdef TORANJ_X64
    if (!tiled.empty()) {
        kernel::dense_avx2(input, rows, width, tiled.data(), bias.data(), output);
        return;
    }
#endif
    for (std::size_t k = 0; k < rows; ++k)
        std::copy(bias.begin(), bias.end(), output + k * width);
    for (std::size_t i = 0; i < width; ++i) {
        const float* row = weights.data() + i * width;
        for (std::size_t k = 0; k < rows; ++k) {
            const float value = input[k * width + i];
            if (value == 0) continue;
            float* y = output + k * width;
            for (std::size_t h = 0; h < width; ++h)
                y[h] += value * row[h];
        }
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
    // Checkpoints from before the newer inputs keep loading: those inputs get zero weights.
    const std::uint32_t file_states = sizes[0], file_actions = sizes[1];
    const bool legacy = file_states == legacy_state_size;
    const bool known_actions = file_actions == MoveActionSize || file_actions == LegacyActionSize ||
                               file_actions == ActionSize;
    if (!file || !((format == "TICHUM01" && legacy && file_actions == MoveActionSize) ||
                   (format == "TICHUM02" && legacy && file_actions == LegacyActionSize) ||
                   (format == "TICHUM03" && known_actions && (legacy || file_states == state_size))) ||
        layers == 0 || sizes[2] < 1 || sizes[2] > 1024)
        throw std::runtime_error("Incompatible move model: " + path.u8string());
    width_ = sizes[2];
    action_count_ = file_actions == MoveActionSize ? MoveActionSize : ActionSize;
    const auto parameters = (std::uint64_t(file_states) + file_actions + 2) * width_ + file_actions +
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
    read(state_weights_, file_states * width_);
    state_weights_.resize(std::size_t(state_size) * width_);
    read(action_weights_, file_actions * width_);
    action_weights_.resize(std::size_t(action_count_) * width_);
    read(bias_, width_);
    hidden_layers_.resize(layers - 1);
    for (auto& layer : hidden_layers_) {
        read(layer.weights, width_ * width_);
        read(layer.bias, width_);
        layer.identity = is_identity(layer.weights, layer.bias);
#ifdef TORANJ_X64
        if (fast_kernels && width_ % 32 == 0 && !layer.identity) {
            layer.tiled.resize(layer.weights.size());
            kernel::tile_columns(layer.weights.data(), width_, layer.tiled.data());
        }
#endif
    }
    read(output_, width_);
    read(skip_, file_actions);
    skip_.resize(action_count_);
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

void MoveModel::score_all(const std::vector<float>& context, const std::vector<Action>& actions,
                          std::vector<float>& scores, std::vector<float>& scratch) const {
    const std::size_t count = actions.size(), width = width_;
    scores.resize(count);
    if (!count) return;
    // The fast hidden layer takes candidates in fours. Padding rows stay zero and are never read back.
    const std::size_t rows = (count + 3) / 4 * 4;
    scratch.resize(2 * rows * width);
    float* current = scratch.data();
    float* next = current + rows * width;
    for (std::size_t k = 0; k < count; ++k) {
        float* x = current + k * width;
        std::copy(context.begin(), context.end(), x);
        project(actions[k].data(), action_count_, action_weights_, x, width);
    }
    for (const auto& layer : hidden_layers_) {
        // ReLU(ReLU(x)) = ReLU(x), so a freshly inserted identity can be skipped.
        if (layer.identity) continue;
        for (std::size_t j = 0; j < count * width; ++j)
            current[j] = std::max(0.f, current[j]);
        std::fill(current + count * width, current + rows * width, 0.f);
        // All candidates share one pass over the weights instead of one pass each.
        dense(current, rows, width, layer.weights, layer.tiled, layer.bias, next);
        std::swap(current, next);
    }
    for (std::size_t k = 0; k < count; ++k) {
        const float* x = current + k * width;
        float sum = 0;
        for (std::size_t h = 0; h < width; ++h)
            sum += std::max(0.f, x[h]) * output_[h];
        for (std::size_t i = 0; i < action_count_; ++i)
            sum += actions[k][i] * skip_[i];
        scores[k] = sum;
    }
}

float MoveModel::score(const std::vector<float>& context, const Action& action,
                       std::vector<float>& scratch) const {
    const std::vector<Action> one{action};
    std::vector<float> result;
    score_all(context, one, result, scratch);
    return result[0];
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
        if (!model_) scores_[i] = actions_[i][Guide];
    }
    if (model_)
        model_->score_all(context_, actions_, scores_, scratch_);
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
        if (!joint()) scores_[i] = actions_[i][StrategyPrior];
    }
    if (joint())
        model_->score_all(context_, actions_, scores_, scratch_);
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
    // A joint network scores both opponents. Other policies keep the original gift to seat 1.
    static const std::vector<int> choices{1, 3};
    return choices.at(choose_option(view, DecisionKind::Dragon, choices, {}));
}

std::optional<CardType> ScoringPolicy::choose_wish(const GameKnowlege& view) {
    static const std::vector<int> choices{0, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14};
    const int rank = choices.at(choose_option(view, DecisionKind::Wish, choices, {}));
    return rank ? std::optional<CardType>(static_cast<CardType>(rank)) : std::nullopt;
}
} // namespace toranj_ai

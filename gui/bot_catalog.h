#pragma once
#include "move_model.h"

#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace table {
constexpr int best_rated_bot = -1;
constexpr int custom_bot = -2;
constexpr int classic_bot = 0;

struct ArenaRating {
    int elo, low, high;
};

struct BotOption {
    int id;
    std::shared_ptr<const toranj_ai::MoveModel> model;
    std::optional<ArenaRating> rating;
    std::wstring label() const;
};

class BotCatalog {
public:
    BotCatalog(std::filesystem::path executable_dir, std::filesystem::path custom_file = {});
    void refresh();
    const std::vector<BotOption>& options() const { return options_; }
    int default_id() const { return custom_.empty() ? options_.front().id : custom_bot; }
    const BotOption& get(int id) const;
    const BotOption& strongest_available() const;

private:
    std::filesystem::path executable_dir_, custom_;
    std::vector<BotOption> options_;
};
} // namespace table

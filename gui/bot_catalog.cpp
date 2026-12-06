#include "bot_catalog.h"
#include "player_rating.h"
#include <algorithm>
#include <fstream>
#include <map>
#include <sstream>

namespace table {
namespace fs = std::filesystem;
using toranj_ai::MoveModel;

namespace {
fs::path champion_directory(const fs::path& executable_dir) {
    std::ifstream location(executable_dir / "champions.source", std::ios::binary);
    std::string line;
    if (std::getline(location, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto live = fs::u8path(line);
        if (live.is_absolute() && fs::is_regular_file(live / "roster.tsv"))
            return live;
    }
    return executable_dir / "champions";
}

std::map<int, BotOption> read_roster(const fs::path& directory, bool& missing_model) {
    std::map<int, BotOption> bots{{classic_bot, {classic_bot, nullptr, {}}}};
    std::ifstream input(directory / "roster.tsv");
    std::string line;
    if (!std::getline(input, line)) return bots;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != "TICHU_CHAMPIONS_1") return bots;
    while (std::getline(input, line)) {
        std::istringstream row(line);
        int width, wins, ties, games;
        ArenaRating rating{};
        std::string digest, extra;
        if (!(row >> width >> digest >> rating.elo >> rating.low >> rating.high >> wins >> ties >> games) ||
            (row >> extra) || width < 0 || width > 1024 || rating.low > rating.elo ||
            rating.high < rating.elo || games <= 0 || wins < 0 || ties < 0 || wins > games - ties)
            continue;
        if (width == classic_bot) {
            if (digest == "classic") bots.at(classic_bot).rating = rating;
            continue;
        }
        if (digest.size() != 64 || digest.find_first_not_of("0123456789abcdef") != std::string::npos)
            continue;
        const auto file = directory / ("width-" + std::to_string(width) + "-" + digest + ".bin");
        try {
            auto model = std::make_shared<MoveModel>(file);
            if (model->width() == static_cast<unsigned>(width))
                bots.emplace(width, BotOption{width, std::move(model), rating});
        } catch (const std::runtime_error&) {
            missing_model = true;
        }
    }
    return bots;
}
} // namespace

std::wstring BotOption::label() const {
    std::wstring name;
    if (id == classic_bot) {
        name = L"Classic";
    } else {
        if (id == best_rated_bot) name = L"Best rated  /  ";
        if (id == custom_bot) name = L"Custom  /  ";
        name += L"Width " + std::to_wstring(model->width());
        if (model->layers() > 1)
            name += L" \u00d7 " + std::to_wstring(model->layers());
    }
    // Show the strength at this table, where trained bots add the endgame search.
    const int elo = rating ? rating->elo + (model ? static_cast<int>(table_search_elo) : 0) : 0;
    return name + (rating ? L"  \u00b7  " + std::to_wstring(elo) + L" Elo" : L"  \u00b7  Unrated");
}

BotCatalog::BotCatalog(fs::path executable_dir, fs::path custom_file)
    : executable_dir_(std::move(executable_dir)), custom_(std::move(custom_file)) {
    refresh();
}

void BotCatalog::refresh() {
    const auto directory = champion_directory(executable_dir_);
    bool missing = false;
    auto bots = read_roster(directory, missing);
    // A publisher can retire the previous weights between reading the index and opening them.
    if (missing) bots = read_roster(directory, missing);
    const auto bundled = executable_dir_ / "move-model.bin";
    if (fs::is_regular_file(bundled)) {
        auto model = std::make_shared<MoveModel>(bundled);
        const auto width = static_cast<int>(model->width());
        bots.emplace(width, BotOption{width, std::move(model), {}});
    }

    std::vector<BotOption> updated;
    const BotOption* best = nullptr;
    for (const auto& [id, bot] : bots) {
        if (id > 0 && bot.rating && (!best || bot.rating->elo > best->rating->elo))
            best = &bot;
    }
    if (best) updated.push_back({best_rated_bot, best->model, best->rating});
    for (const auto& [id, bot] : bots)
        if (id > 0) updated.push_back(bot);
    updated.push_back(bots.at(classic_bot));
    if (!custom_.empty()) {
        auto model = std::make_shared<MoveModel>(custom_);
        std::optional<ArenaRating> rating;
        const auto same_width = bots.find(static_cast<int>(model->width()));
        if (same_width != bots.end() && model->same_weights(*same_width->second.model))
            rating = same_width->second.rating;
        updated.push_back({custom_bot, std::move(model), rating});
    }
    options_ = std::move(updated);
}

const BotOption& BotCatalog::get(int id) const {
    const auto it = std::find_if(options_.begin(), options_.end(),
                                 [id](const BotOption& bot) { return bot.id == id; });
    return it == options_.end() ? options_.front() : *it;
}

const BotOption& BotCatalog::strongest_available() const {
    // A rated champion is first, followed by the portable model when there is no roster.
    const auto model = std::find_if(options_.begin(), options_.end(),
                                    [](const BotOption& option) { return option.model != nullptr; });
    return model == options_.end() ? get(classic_bot) : *model;
}
} // namespace table

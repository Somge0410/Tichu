#include "player_rating.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <iomanip>
#include <string>

namespace table {
namespace fs = std::filesystem;

namespace {
// Game Elo per round Elo, measured as GAME_PER_ROUND in training/champions.py.
constexpr double game_per_round = 2.64;
// Players improve, so every round forgets a little. The estimate settles near 51 Elo, which weighs
// roughly the last 1,300 rounds.
constexpr double drift = 2;
constexpr char header[] = "TORANJ_PLAYER_1";
} // namespace

double game_per_round_elo() { return game_per_round; }

double PlayerRating::expected_score(double bots) const {
    // Your team's round Elo edge is half of yours, converted from game Elo.
    const double edge = (elo - bots) / 2 / game_per_round_elo();
    return 1 / (1 + std::pow(10., -edge / 400));
}

double PlayerRating::update(double bots, int margin) {
    // A Glicko step: each round is a win, tie or loss whose odds follow the logistic of half your Elo
    // difference to the bots. Surprising results move the rating most, and each round narrows it.
    const double score = margin > 0 ? 1 : margin < 0 ? 0 : .5;
    const double expected = expected_score(bots);
    const double slope = std::log(10.) / 400 / (2 * game_per_round_elo());
    const double variance = 1 / (1 / (spread * spread) + slope * slope * expected * (1 - expected));
    const double change = variance * slope * (score - expected);
    elo += change;
    spread = std::sqrt(std::min(variance + drift, initial_spread * initial_spread));
    ++rounds;
    return change;
}

fs::path default_rating_file() {
    wchar_t* value = nullptr;
    std::size_t length = 0;
    if (_wdupenv_s(&value, &length, L"APPDATA") || !value) return {};
    fs::path folder(value);
    std::free(value);
    return folder.empty() ? fs::path{} : folder / L"Chahar Toranj" / L"player-rating.txt";
}

PlayerRating load_rating(const fs::path& file) {
    std::ifstream input(file);
    std::string line;
    PlayerRating stored;
    if (!std::getline(input, line)) return {};
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line != header || !(input >> stored.elo >> stored.spread >> stored.rounds) || !std::isfinite(stored.elo) ||
        !(stored.spread > 0 && stored.spread <= PlayerRating::initial_spread) || stored.rounds < 0)
        return {};
    return stored;
}

void save_rating(const fs::path& file, const PlayerRating& rating) {
    if (file.empty()) return;
    std::error_code error;
    fs::create_directories(file.parent_path(), error);
    auto tmp = file;
    tmp += L".tmp";
    {
        std::ofstream output(tmp, std::ios::trunc);
        output << header << '\n'
               << std::setprecision(17) << rating.elo << ' ' << rating.spread << ' ' << rating.rounds << '\n';
        if (!output) return;
    }
    // Replacing in one step keeps the previous rating whole if the table closes mid-write.
    fs::rename(tmp, file, error);
}
} // namespace table

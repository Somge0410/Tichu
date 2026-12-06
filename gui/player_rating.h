#pragma once

#include <filesystem>

namespace table {
// Your Elo on the bot ladder's scale (training/champions.py). The ladder fits round Elo, the logistic share
// of rounds won, and shows game Elo = 2.64 x round Elo with the hand planner fixed at 1500.
struct PlayerRating {
    static constexpr double initial = 1500, initial_spread = 500;
    double elo = initial;
    // Standard deviation of the estimate. It shrinks with every rated round.
    double spread = initial_spread;
    int rounds = 0;

    // Your team's expected share of rounds when you and a bot partner face two bots rated `bots`, with
    // ties counting half. A team plays at the average strength of its two players.
    double expected_score(double bots) const;
    // Learn from one round your team won by `margin` points (negative for a loss). Returns the change.
    double update(double bots, int margin);
    bool provisional() const { return spread > 100; }
};

// The table's bots search on top of their network, which the ladder's direct matches leave out. With
// toranj_ai::table_search(), the width-512 champion won 59.5% +/- 1.5% of rounds against itself without it on
// 1,024 duplicate deals: 67 round Elo, or 177 game Elo (95% range 148 to 206).
constexpr double table_search_elo = 177;

double game_per_round_elo();
std::filesystem::path default_rating_file();
PlayerRating load_rating(const std::filesystem::path& file);
void save_rating(const std::filesystem::path& file, const PlayerRating& rating);
} // namespace table

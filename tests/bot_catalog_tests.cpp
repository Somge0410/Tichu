#include "bot_catalog.h"
#include "bomb_control.h"
#include "cards.h"
#include "player_rating.h"
#include "table_exchange.h"
#include <cmath>
#include <fstream>
#include <iostream>
#include <random>

void bomb_button() {
    table::BombControl button;
    const MoveInfo eights{CardStack{15} << static_cast<int>(Cards::Blue8), Bomb, Beat_Value::Eight, 4};
    const MoveInfo nines{CardStack{15} << static_cast<int>(Cards::Blue9), Bomb, Beat_Value::Nine, 4};
    const MoveInfo single{cardBit(Cards::Blue7), Single, Beat_Value::Seven, 1};
    button.set_hand(eights.cards | nines.cards);
    const std::vector<MoveInfo> legal{single, eights, nines, {}};
    if (!button.available(single) || button.available(nines) || !button.take_request(legal).empty())
        throw std::runtime_error("Repeated bomb checks must proceed without a click");
    button.toggle();
    if (button.take_request(legal) != std::vector<std::size_t>{1, 2} || !button.take_request(legal).empty())
        throw std::runtime_error("A click must expose exactly the legal bombs once");
    button.played(cardBit(Cards::Blue8));
    button.toggle();
    if (!button.available(eights) || button.take_request({nines, {}}) != std::vector<std::size_t>{0})
        throw std::runtime_error("The remaining bomb must be usable out of turn");
    button.toggle();
    button.cancel();
    if (!button.take_request({nines, {}}).empty()) throw std::runtime_error("Stale bomb request");
    button.played(nines.cards);
    if (button.holds_bomb()) throw std::runtime_error("Button offered a broken bomb");
}

void exchange_animation() {
    const std::array<CardStack, 3> given{cardBit(Cards::Dog), cardBit(Cards::Dragon), cardBit(Cards::Red5)};
    const std::array<CardStack, 3> received{cardBit(Cards::Phoenix), cardBit(Cards::Blue3), cardBit(Cards::Mahjong)};
    const CardStack final_hand = cardBit(Cards::GreenAce) | received[0] | received[1] | received[2];
    CardStack expected = cardBit(Cards::GreenAce) | given[0] | given[1] | given[2];
    const int recipients[3][4] = {{3, 0, 1, 2}, {2, 3, 0, 1}, {1, 2, 3, 0}};
    for (int i = 0; i < 3; ++i) {
        const table::ExchangeFrame before(static_cast<float>(i)), flying(i + .5f), after(i + 1.f);
        if (before.hand(final_hand, given, received) != expected || before.travel != 0)
            throw std::runtime_error("Exchange started with the wrong hand");
        for (int from = 0; from < 4; ++from) {
            const int to = recipients[i][from];
            const auto visible = from == 0 ? given[i] : to == 0 ? received[3 - from] : CardStack{};
            if (flying.recipient(from) != to || flying.face(from, given, received) != visible)
                throw std::runtime_error("Incorrect destination or revealed private exchange card");
        }
        expected &= ~given[i];
        if (flying.hand(final_hand, given, received) != expected)
            throw std::runtime_error("In-flight card appeared in the hand");
        expected |= received[2 - i];
        if (after.hand(final_hand, given, received) != expected)
            throw std::runtime_error("Arriving card is missing from the hand");
    }
}

void player_rating(const std::filesystem::path& root) {
    using table::PlayerRating;
    PlayerRating rating;
    // A tie between equals teaches nothing but still narrows the estimate.
    if (std::abs(rating.update(1500, 0)) > 1e-12 || rating.spread >= PlayerRating::initial_spread)
        throw std::runtime_error("An expected round moved the rating or kept its uncertainty");
    if (rating.update(1500, 200) <= 0 || rating.update(1500, -200) >= 0)
        throw std::runtime_error("Winning must raise the rating and losing must lower it");
    // A win against stronger bots earns more, and a loss against them costs less.
    if (PlayerRating{}.update(1900, 10) <= PlayerRating{}.update(1100, 10) ||
        PlayerRating{}.update(1900, -10) <= PlayerRating{}.update(1100, -10))
        throw std::runtime_error("The update ignored the bots' strength");

    // A player 300 Elo above the bots is found from wins and losses alone.
    std::mt19937 random(7);
    PlayerRating learner;
    const PlayerRating truth{1900};
    std::bernoulli_distribution wins(truth.expected_score(1600));
    for (int round = 0; round < 3000; ++round)
        learner.update(1600, wins(random) ? 50 : -50);
    if (std::abs(learner.elo - 1900) > 200 || learner.spread > 75 || learner.rounds != 3000)
        throw std::runtime_error("The rating did not converge to the player's strength");

    const auto file = root / "player" / "player-rating.txt";
    table::save_rating(file, learner);
    const auto loaded = table::load_rating(file);
    if (loaded.elo != learner.elo || loaded.spread != learner.spread || loaded.rounds != learner.rounds)
        throw std::runtime_error("The saved rating did not load exactly");
    std::ofstream(file) << "TORANJ_PLAYER_1\n1600 -4 12\n";
    if (table::load_rating(file).rounds || table::load_rating(root / "missing.txt").elo != PlayerRating::initial)
        throw std::runtime_error("A damaged or missing rating file must start fresh");
}

int main(int argc, char** argv) {
    try {
        bomb_button();
        exchange_animation();
        if (argc != 2) throw std::invalid_argument("Expected a test catalog directory");
        const auto root = std::filesystem::u8path(argv[1]);
        player_rating(root);
        table::BotCatalog portable(root);
        const auto& best = portable.get(portable.default_id());
        if (portable.strongest_available().model != best.model)
            throw std::runtime_error("Advice must use the highest-rated champion");
        if (best.id != table::best_rated_bot || best.model->width() != 256 || best.model->layers() != 2 ||
            best.label().find(L"256 \u00d7 2") == std::wstring::npos || !best.rating ||
            portable.get(96).model->width() != 96 || portable.get(0).model || !portable.get(0).rating)
            throw std::runtime_error("Incorrect portable roster, default champion, or classic bot");
        table::BotCatalog custom(root / "out-of-tree", root / "winner.bin");
        const auto rating = custom.get(table::custom_bot).rating;
        if (custom.default_id() != table::custom_bot || !rating || rating->elo != portable.get(96).rating->elo ||
            custom.strongest_available().model != custom.get(table::best_rated_bot).model)
            throw std::runtime_error("Explicit checkpoint is missing its measured rating");
        table::BotCatalog unrated(root, root / "uncertain.bin");
        if (unrated.get(table::custom_bot).rating)
            throw std::runtime_error("An unmeasured checkpoint borrowed another model's rating");
        auto in_match = portable.get(256).model;
        std::filesystem::rename(root / "champions" / "roster.tsv", root / "saved.tsv");
        portable.refresh();
        if (portable.default_id() != 96 || portable.get(96).rating || in_match->width() != 256 ||
            portable.strongest_available().id != 96)
            throw std::runtime_error("Missing roster broke bundled play or an active match");
        table::BotCatalog standalone(root / "out-of-tree", root / "winner.bin");
        table::BotCatalog classic_only(root / "out-of-tree");
        if (standalone.strongest_available().id != table::custom_bot ||
            classic_only.strongest_available().id != table::classic_bot)
            throw std::runtime_error("Advice must use an available standalone model before falling back to Classic");
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}

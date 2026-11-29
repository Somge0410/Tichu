#include "game.h"

#include "move_model.h"
#include <iostream>
#include <sstream>
#include <string>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>

namespace {
struct ConsoleLogEncoding {
    explicit ConsoleLogEncoding(bool logging) {
        DWORD mode;
        if (logging && GetConsoleMode(GetStdHandle(STD_OUTPUT_HANDLE), &mode)) {
            previous = GetConsoleOutputCP();
            SetConsoleOutputCP(CP_UTF8);
        }
    }
    ~ConsoleLogEncoding() {
        if (previous) SetConsoleOutputCP(previous);
    }
    UINT previous = 0;
};
}
#endif

int main(int argc, char* argv[]) {
#ifdef TORANJ_PROFILE_BUILD
    bool profiling = true;
#else
    bool profiling = false;
#endif
    bool with_log = false;
    std::optional<toranj_ai::MoveModel> model;
    for (int i = 1; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--profile") profiling = true;
        else if (option == "--log") with_log = true;
        else if (option == "--model" && i + 1 < argc) {
            try { model.emplace(std::filesystem::u8path(argv[++i])); }
            catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
        }
        else {
            std::cerr << "Usage: ChaharToranjConsole [--profile] [--log] [--model FILE]\n";
            return 1;
        }
    }
#ifdef _WIN32
    const ConsoleLogEncoding log_encoding(with_log);
#endif
    const auto play_game = [&](int limit) {
        Game game;
        std::array<std::optional<toranj_ai::ScoringPolicy>, 4> bots;
        if (model) {
            for (int seat = 0; seat < 4; ++seat) {
                auto& policy = bots[seat].emplace(&*model);
                if (model->joint()) game.set_controller(seat, &policy);
                else game.set_move_policy(seat, &policy);
            }
        }
        if (with_log) game.play_game<true>(limit);
        else game.play_game<false>(limit);
    };
    if (profiling) {
        std::cout << "Profiling game: point limit 10000.\n";
        play_game(10000);
        return 0;
    }
    std::string input;
    while (true) {
        int limit = 500;
        while (true) {
            std::cout << "Punktelimit eingeben (Enter = 500): ";
            if (!std::getline(std::cin, input)) {
                return 0;
            }
            if (input.empty()) {
                break;
            }

            std::istringstream input_stream(input);
            int entered_limit;
            char trailing_character;
            if (input_stream >> entered_limit && !(input_stream >> trailing_character) && entered_limit > 0) {
                limit = entered_limit;
                break;
            }

            std::cout << "Bitte eine positive ganze Zahl eingeben.\n";
        }

        play_game(limit);
    }
}

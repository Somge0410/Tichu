#include "game.h"

#include <iostream>
#include <sstream>
#include <string>

int main(int argc, char* argv[]) {
#ifdef TICHU_PROFILE_BUILD
    bool profiling = true;
#else
    bool profiling = false;
#endif
    bool with_log = false;
    for (int i = 1; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--profile") profiling = true;
        else if (option == "--log") with_log = true;
        else {
            std::cerr << "Usage: Tichu [--profile] [--log]\n";
            return 1;
        }
    }
    const auto play_game = [with_log](int limit) {
        Game game;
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

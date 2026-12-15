// Test-only adapter: expose the native legal-move generator without starting UCI
// or loading an NNUE. The production source remains the included calvin.cpp.
#define main calvin_engine_main
#include "calvin.cpp"
#undef main

int main() {
    using namespace calvin;
    const std::pair<const char*, MoveGenFilter> filters[] = {
        {"ALL", MoveGenFilter::ALL},
        {"NOISY", MoveGenFilter::NOISY},
        {"QUIET", MoveGenFilter::QUIET},
        {"CAPTURES_ONLY", MoveGenFilter::CAPTURES_ONLY}
    };

    std::string line;
    while (std::getline(std::cin, line)) {
        const size_t first = line.find('|');
        const size_t second = first == std::string::npos ? first : line.find('|', first + 1);
        if (first == std::string::npos || second == std::string::npos) {
            std::cerr << "Malformed move-generation corpus row\n";
            return 2;
        }
        const std::string id = line.substr(0, first);
        const std::string mode = line.substr(first + 1, second - first - 1);
        const std::string fen = line.substr(second + 1);
        UCI_CHESS960 = mode == "960";

        Board board;
        if (!board.set_fen(fen)) {
            std::cerr << "C++ rejected corpus FEN at row " << id << ": " << fen << '\n';
            return 3;
        }
        for (const auto& filter : filters) {
            const auto moves = generate_legal_filtered(board, filter.second);
            std::cout << id << '|' << filter.first << '|';
            for (size_t i = 0; i < moves.size(); ++i) {
                if (i) std::cout << ',';
                std::cout << move_to_uci(moves[i]) << ':' << moves[i].flag();
            }
            std::cout << '\n';
        }
    }
    return 0;
}

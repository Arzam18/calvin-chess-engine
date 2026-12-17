#define main calvin_engine_main
#include "calvin.cpp"
#undef main

int main() {
    using namespace calvin;
    std::string line;
    while (std::getline(std::cin, line)) {
        const size_t first = line.find('|');
        const size_t second = first == std::string::npos ? first : line.find('|', first + 1);
        if (first == std::string::npos || second == std::string::npos) return 2;
        const std::string id = line.substr(0, first);
        const std::string fen = line.substr(first + 1, second - first - 1);
        const std::string movesText = line.substr(second + 1);
        Board board;
        if (!board.set_fen(fen)) { std::cout << id << "|REJECT\n"; continue; }
        std::istringstream moves(movesText);
        std::string token;
        bool valid = true;
        while (moves >> token) {
            const auto legal = generate_legal(board);
            const auto it = std::find_if(legal.begin(), legal.end(), [&](Move m) { return move_to_uci(m) == token; });
            if (it == legal.end()) { valid = false; break; }
            board.do_move(*it);
        }
        std::cout << id << '|' << (valid ? board.fen_for_uci() : "ILLEGAL") << '\n';
    }
}

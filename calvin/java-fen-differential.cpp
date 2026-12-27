// Test-only adapter for the production native FEN parser.
#define main calvin_engine_main
#include "calvin.cpp"
#undef main

int main() {
    using namespace calvin;
    std::string line;
    while (std::getline(std::cin, line)) {
        const size_t split = line.find('|');
        if (split == std::string::npos) return 2;
        const std::string id = line.substr(0, split);
        const std::string fen = line.substr(split + 1);
        Board board;
        std::cout << id << '|' << (board.set_fen(fen) ? "ACCEPT" : "REJECT") << '\n';
    }
}

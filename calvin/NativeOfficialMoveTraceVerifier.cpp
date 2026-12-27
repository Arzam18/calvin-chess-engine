// Test-only native verifier. Include the production implementation so this test
// exercises the exact Board, legal move generator, incremental NNUE updater and evaluator.
#define main calvin_engine_program_main
#include "calvin.cpp"
#undef main

#include <sstream>
using namespace calvin;

static std::vector<std::string> split_field(const std::string& value, char delimiter) {
    std::vector<std::string> out;
    std::stringstream stream(value);
    std::string item;
    while (std::getline(stream, item, delimiter)) out.push_back(item);
    return out;
}

int main() {
    if (!NET.load()) {
        std::cerr << "FAIL: native verifier could not load verified NNUE from working directory\n";
        return 2;
    }
    std::string line;
    size_t sequenceCount = 0, plyCount = 0;
    while (std::getline(std::cin, line)) {
        if (line.empty()) continue;
        const auto fields = split_field(line, '\t');
        if (fields.size() != 7 || fields[0] != "TRACE") {
            std::cerr << "FAIL: malformed Java trace record\n";
            return 3;
        }
        const std::string& name = fields[1];
        UCI_CHESS960 = fields[2] == "1";
        Board board;
        if (!board.set_fen(fields[3])) {
            std::cerr << "FAIL: native rejected root FEN for " << name << "\n";
            return 4;
        }
        const auto moves = split_field(fields[4], ',');
        const auto expected = split_field(fields[5], ',');
        const auto expectedUndos = split_field(fields[6], ',');
        if (moves.size() != expected.size() || moves.size() != expectedUndos.size() || moves.empty()) {
            std::cerr << "FAIL: move/evaluation trace length mismatch for " << name << "\n";
            return 5;
        }
        Accumulator current;
        rebuild_accumulator(board, current);
        std::vector<Accumulator> accumulatorStack{current};
        std::vector<Undo> undoStack;
        for (size_t ply = 0; ply < moves.size(); ++ply) {
            const auto legal = generate_legal(board);
            auto it = std::find_if(legal.begin(), legal.end(), [&](Move m) {
                return move_to_uci(m) == moves[ply];
            });
            if (it == legal.end()) {
                std::cerr << "FAIL: native cannot find Java move " << moves[ply]
                          << " in " << name << " ply " << (ply + 1) << "\n";
                return 6;
            }
            Undo undo = board.do_move(*it);
            undoStack.push_back(undo);
            Accumulator next;
            update_accumulator(board, undo, current, next);
            const int actual = evaluate(board, next);
            int wanted = 0;
            try { wanted = std::stoi(expected[ply]); }
            catch (...) {
                std::cerr << "FAIL: invalid expected Java evaluation in " << name << "\n";
                return 7;
            }
            if (actual != wanted) {
                std::cerr << "FAIL: official-network incremental eval mismatch in " << name
                          << " ply " << (ply + 1) << " move " << moves[ply]
                          << ": Java=" << wanted << " native=" << actual << "\n";
                return 8;
            }
            Accumulator rebuilt;
            rebuild_accumulator(board, rebuilt);
            if (!same_accumulator(next, rebuilt)) {
                std::cerr << "FAIL: native incremental accumulator differs from full refresh in "
                          << name << " ply " << (ply + 1) << "\n";
                return 9;
            }
            current = next;
            accumulatorStack.push_back(current);
            ++plyCount;
        }
        for (size_t reverse = 0; reverse < moves.size(); ++reverse) {
            const size_t ply = moves.size() - reverse - 1;
            board.undo_move(undoStack.back());
            undoStack.pop_back();
            accumulatorStack.pop_back();
            const Accumulator& restored = accumulatorStack.back();
            const int actual = evaluate(board, restored);
            int wanted = 0;
            try { wanted = std::stoi(expectedUndos[reverse]); }
            catch (...) {
                std::cerr << "FAIL: invalid Java undo evaluation in " << name << "\n";
                return 11;
            }
            if (actual != wanted) {
                std::cerr << "FAIL: official-network undo eval mismatch in " << name
                          << " reverse-step " << (reverse + 1) << " (after undoing ply " << (ply + 1)
                          << "): Java=" << wanted << " native=" << actual << "\n";
                return 12;
            }
            Accumulator rebuilt;
            rebuild_accumulator(board, rebuilt);
            if (!same_accumulator(restored, rebuilt)) {
                std::cerr << "FAIL: native accumulator failed to restore during undo in " << name
                          << " reverse-step " << (reverse + 1) << "\n";
                return 13;
            }
        }
        ++sequenceCount;
        std::cout << "NATIVE_MOVE_TRACE " << name << " PASS plies=" << moves.size()
                  << " undos=" << moves.size() << "\n";
    }
    if (sequenceCount != 5 || plyCount < 250) {
        std::cerr << "FAIL: incomplete official trace coverage: sequences=" << sequenceCount
                  << " plies=" << plyCount << "\n";
        return 10;
    }
    std::cout << "PASS: Java/native incremental move and undo trace parity sequences="
              << sequenceCount << " plies=" << plyCount << " undos=" << plyCount << "\n";
    return 0;
}

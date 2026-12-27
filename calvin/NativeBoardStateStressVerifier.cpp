// Deterministic stress test for Board make/unmake state integrity.
// Includes the production implementation so all transitions use production code.
#define main calvin_engine_program_main
#include "calvin.cpp"
#undef main

#include <random>
using namespace calvin;

static bool same_board_state(const Board& a, const Board& b) {
    return a.sq == b.sq && a.piece_bb == b.piece_bb && a.colour_bb == b.colour_bb
        && a.occupied == b.occupied && a.white_to_move == b.white_to_move
        && a.rights == b.rights && a.ep == b.ep && a.halfmove == b.halfmove
        && a.fullmove == b.fullmove && a.key == b.key && a.pawn_key == b.pawn_key
        && a.non_pawn_keys == b.non_pawn_keys
        && a.castle_rook_squares == b.castle_rook_squares
        && a.key_history == b.key_history && a.move_history == b.move_history
        && a.history_start_fen == b.history_start_fen;
}

static bool validate_state(const Board& b, const std::string& label, std::string& why) {
    if (!b.bitboards_consistent()) { why = label + ": mailbox/bitboard mismatch"; return false; }
    Board rebuilt = b;
    rebuilt.refresh_key();
    if (b.key != rebuilt.key || b.pawn_key != rebuilt.pawn_key || b.non_pawn_keys != rebuilt.non_pawn_keys) {
        why = label + ": incremental Zobrist keys differ from full recomputation"; return false;
    }
    if (b.key_history.empty() || b.key_history.back() != b.key) {
        why = label + ": key-history tail does not match current key"; return false;
    }
    if (b.move_history.size() + 1 != b.key_history.size()) {
        why = label + ": move/key history lengths are inconsistent"; return false;
    }
    return true;
}

int main() {
    struct Fixture { const char* name; const char* fen; bool chess960; int plies; };
    const Fixture fixtures[] = {
        {"startpos", "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1", false, 240},
        {"kiwipete", "r3k2r/p1ppqpb1/bn2pnp1/2pP4/1p2P3/2N2N2/PPQBBPPP/R3K2R w KQkq - 0 1", false, 180},
        {"pawn-endgame", "8/2p5/3p4/1P1P4/2P5/8/5k2/6K1 w - - 0 1", false, 120},
        {"en-passant", "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1", false, 80},
        {"orthodox-castling", "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1", false, 100},
        {"chess960", "4k3/8/8/8/8/8/8/3K3R w H - 0 1", true, 80}
    };
    std::mt19937_64 rng(0x77CA1F1FULL);
    size_t totalPlies = 0, totalUndos = 0;
    const bool oldChess960 = UCI_CHESS960;
    for (const Fixture& f : fixtures) {
        UCI_CHESS960 = f.chess960;
        Board board;
        if (!board.set_fen(f.fen)) { std::cerr << "FAIL: cannot parse " << f.name << " FEN\n"; return 2; }
        const Board root = board;
        std::vector<Undo> undos;
        std::vector<Board> snapshots;
        undos.reserve(f.plies); snapshots.reserve(f.plies);
        std::string why;
        if (!validate_state(board, std::string(f.name) + " root", why)) { std::cerr << "FAIL: " << why << "\n"; return 3; }
        for (int ply = 0; ply < f.plies; ++ply) {
            auto legal = generate_legal(board);
            if (legal.empty()) break;
            const Move move = legal[static_cast<size_t>(rng() % legal.size())];
            snapshots.push_back(board);
            undos.push_back(board.do_move(move));
            if (!validate_state(board, std::string(f.name) + " ply " + std::to_string(ply + 1), why)) {
                std::cerr << "FAIL: " << why << " move=" << move_to_uci(move) << "\n"; return 4;
            }
            ++totalPlies;
        }
        for (size_t i = undos.size(); i > 0; --i) {
            board.undo_move(undos.back()); undos.pop_back();
            if (!same_board_state(board, snapshots[i - 1])) {
                std::cerr << "FAIL: " << f.name << " reverse step " << (undos.size() + 1)
                          << " did not restore the exact board/history state\n"; return 5;
            }
            if (!validate_state(board, std::string(f.name) + " undo " + std::to_string(i), why)) {
                std::cerr << "FAIL: " << why << "\n"; return 6;
            }
            ++totalUndos;
        }
        if (!same_board_state(board, root)) {
            std::cerr << "FAIL: " << f.name << " did not return to exact root state\n"; return 7;
        }
        std::cout << "BOARD_STATE " << f.name << " PASS plies=" << snapshots.size()
                  << " undos=" << snapshots.size() << "\n";
    }
    UCI_CHESS960 = oldChess960;
    if (totalPlies < 500 || totalPlies != totalUndos) {
        std::cerr << "FAIL: insufficient stress coverage plies=" << totalPlies << " undos=" << totalUndos << "\n"; return 8;
    }
    std::cout << "PASS: exact Board state, bitboards, main/pawn/non-pawn hashes and history verified across "
              << totalPlies << " legal plies and " << totalUndos << " undos\n";
    return 0;
}

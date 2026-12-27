// Calvin 6.1.1 native C++ port (source-derived implementation).
// Based on Calvin by Dan Kelsey (MIT License; see LICENSE).
// Native conversion implementation: 2026.
// This port implements Calvin's 768x1024, 16-bucket SCReLU NNUE and a documented
// core UCI subset. Search/move-generation are native C++ implementations of
// the source engine's design; see PORT-AUDIT.md for remaining parity gaps.

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <charconv>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <future>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <mutex>
#include <new>
#include <shared_mutex>
#include <numeric>
#include <optional>
#include <sstream>
#include <string>
#include <stdexcept>
#include <thread>
#include <utility>
#include <unordered_map>
#include <vector>

#ifndef CALVIN_SCOREDATA_TIMEOUT_SECONDS
#define CALVIN_SCOREDATA_TIMEOUT_SECONDS 15
#endif

#if defined(_WIN32)
  #include <io.h>
#else
  #include <unistd.h>
#endif

#if defined(__aarch64__) || defined(__ARM_NEON)
  #include <arm_neon.h>
  #define CALVIN_NEON 1
#else
  #define CALVIN_NEON 0
#endif

// NNUE Finny-cache prefetch is experimental and disabled by default until
// measured on the target ARM64 core. Set to 32 (one four-vector tile) or 64
// (two tiles) at compile time to compare lookahead distances.
#ifndef CALVIN_NNUE_PREFETCH_DISTANCE
#define CALVIN_NNUE_PREFETCH_DISTANCE 0
#endif
static_assert(CALVIN_NNUE_PREFETCH_DISTANCE==0 ||
              CALVIN_NNUE_PREFETCH_DISTANCE==32 ||
              CALVIN_NNUE_PREFETCH_DISTANCE==64,
              "NNUE prefetch distance must be 0, 32, or 64 hidden values");

// Sorting very short Finny delta lists can cost more than the locality it
// provides. Keep the cutoff configurable for target-device benchmarking.
#ifndef CALVIN_NNUE_ROW_SORT_THRESHOLD
#define CALVIN_NNUE_ROW_SORT_THRESHOLD 4
#endif
static_assert(CALVIN_NNUE_ROW_SORT_THRESHOLD>=1 &&
              CALVIN_NNUE_ROW_SORT_THRESHOLD<=128,
              "NNUE row-sort threshold must be between 1 and 128");

#ifdef CALVIN_EMBEDDED_NET
extern "C" {
extern const unsigned char calvin_net_begin[];
extern const unsigned char calvin_net_end[];
}
#endif

namespace calvin {

std::atomic<bool> UCI_OUTPUT_ENABLED{true};
std::atomic<bool> UCI_PRETTY_ENABLED{false};
int tunable_value(const char* name,int fallback);
int see_value(int type);
static int lmr_table_reduction(bool capture, int depth, int moveCount);

constexpr int MAX_PLY = 256; // Matches Java Search.MAX_DEPTH.
constexpr int INF = 32767; // Matches Java Score.MAX / -Score.MIN.
constexpr int MATE = 32766; // Matches Java Score.MATE.
constexpr int MATE_BOUND = MATE - MAX_PLY;
// Exact equivalents of Java Score.isDefined() and Score.isMate(). Score.MIN
// (-32767) is an undefined sentinel, not a mate score.
constexpr bool score_is_defined(int score) { return score >= -MATE && score <= MATE; }
constexpr bool score_is_mate(int score) { return score_is_defined(score) && (score >= 0 ? score : -score) >= MATE_BOUND; }
static_assert(!score_is_defined(-INF) && !score_is_mate(-INF), "Java Score.MIN is an undefined sentinel");
static_assert(score_is_mate(MATE_BOUND) && score_is_mate(-MATE_BOUND), "mate threshold must match Java");
static_assert(!score_is_mate(MATE_BOUND - 1), "scores below the mate threshold are not mates");
constexpr int HIDDEN = 1024;
constexpr int INPUTS = 768;
constexpr int BUCKETS = 16;
constexpr int NO_SQ = -1;
constexpr int WHITE = 0;
constexpr int BLACK = 1;
bool UCI_CHESS960 = false;
constexpr int CASTLE_WK = 0, CASTLE_WQ = 1, CASTLE_BK = 2, CASTLE_BQ = 3;
constexpr int CASTLE_BITS[4] = {1,2,4,8};

enum PieceType : int { PAWN = 0, KNIGHT = 1, BISHOP = 2, ROOK = 3, QUEEN = 4, KING = 5 };
enum MoveFlag : int { QUIET = 0, EN_PASSANT = 1, CASTLING = 2, DOUBLE_PUSH = 3,
                      PROMOTE_Q = 4, PROMOTE_N = 5, PROMOTE_R = 6, PROMOTE_B = 7 };

inline int file_of(int sq) { return sq & 7; }
inline int rank_of(int sq) { return sq >> 3; }
inline int square(int file, int rank) { return rank * 8 + file; }
inline int flip_rank(int sq) { return sq ^ 56; }
inline int flip_file(int sq) { return sq ^ 7; }
inline int colour_of(int pc) { return pc >= 7 ? BLACK : WHITE; }
inline int type_of(int pc) { return pc ? (pc - 1) % 6 : -1; }
inline int make_piece(int type, int colour) { return 1 + type + (colour ? 6 : 0); }
inline bool is_slider(int t) { return t == BISHOP || t == ROOK || t == QUEEN; }
inline int popcount64(uint64_t x) { return __builtin_popcountll(x); }
inline int lsb(uint64_t x) { return __builtin_ctzll(x); }

struct Move {
    uint16_t v = 0;
    Move() = default;
    Move(int from, int to, int flag = QUIET) : v(static_cast<uint16_t>(from | (to << 6) | (flag << 12))) {}
    int from() const { return v & 63; }
    int to() const { return (v >> 6) & 63; }
    int flag() const { return (v >> 12) & 15; }
    bool promotion() const { return flag() >= PROMOTE_Q; }
    bool ep() const { return flag() == EN_PASSANT; }
    bool castle() const { return flag() == CASTLING; }
    int promo_type() const {
        switch (flag()) { case PROMOTE_Q: return QUEEN; case PROMOTE_N: return KNIGHT;
            case PROMOTE_R: return ROOK; case PROMOTE_B: return BISHOP; default: return -1; }
    }
    explicit operator bool() const { return v != 0; }
    bool operator==(const Move& o) const { return v == o.v; }
    bool operator!=(const Move& o) const { return v != o.v; }
};

std::string sq_name(int sq) {
    if (sq < 0 || sq >= 64) return "-";
    std::string s = "a1";
    s[0] = static_cast<char>('a' + file_of(sq));
    s[1] = static_cast<char>('1' + rank_of(sq));
    return s;
}

std::string move_to_uci(Move m) {
    if (!m) return "0000";
    std::string s = sq_name(m.from()) + sq_name(m.to());
    switch (m.promo_type()) {
        case QUEEN: s += 'q'; break; case ROOK: s += 'r'; break;
        case BISHOP: s += 'b'; break; case KNIGHT: s += 'n'; break; default: break;
    }
    return s;
}

bool parse_square(const std::string& s, int& out) {
    if (s.size() != 2 || s[0] < 'a' || s[0] > 'h' || s[1] < '1' || s[1] > '8') return false;
    out = square(s[0] - 'a', s[1] - '1'); return true;
}

struct Zobrist {
    uint64_t piece[13][64]{};
    uint64_t side = 0;
    uint64_t castle[16]{};
    // The Java source hashes castling availability only, not Chess960 rook squares.
    // Keep this compatibility array zeroed rather than consuming extra RNG values.
    uint64_t castleRook[4][64]{};
    uint64_t ep[9]{};
    Zobrist() {
        // Reproduce java.util.Random(18061995).nextLong() exactly. In particular,
        // Java's second next(32) is a signed int promoted to long before addition.
        constexpr uint64_t multiplier = 0x5DEECE66DULL;
        constexpr uint64_t addend = 0xBULL;
        constexpr uint64_t mask = (1ULL << 48) - 1;
        uint64_t seed = (18061995ULL ^ multiplier) & mask;
        auto next32 = [&]() -> uint32_t {
            seed = (seed * multiplier + addend) & mask;
            return static_cast<uint32_t>(seed >> 16);
        };
        auto nextLong = [&]() -> uint64_t {
            const int32_t high = static_cast<int32_t>(next32());
            const int32_t low = static_cast<int32_t>(next32());
            const uint64_t highPart = static_cast<uint64_t>(static_cast<uint32_t>(high)) << 32;
            return highPart + static_cast<uint64_t>(static_cast<int64_t>(low));
        };
        // Java Key initializes in [square][colour][piece-type] order.
        for (int sq = 0; sq < 64; ++sq) {
            for (int type = PAWN; type <= KING; ++type) {
                piece[make_piece(type, WHITE)][sq] = nextLong();
                piece[make_piece(type, BLACK)][sq] = nextLong();
            }
        }
        for (auto& value : castle) value = nextLong();
        for (auto& value : ep) value = nextLong();
        side = nextLong();
    }
};
Zobrist Z;

struct Undo {
    Move move{};
    int moving = 0;
    int captured = 0;
    int captured_sq = NO_SQ;
    int rights = 0;
    int ep = NO_SQ;
    int halfmove = 0;
    int fullmove = 1;
    uint64_t key = 0;
    uint64_t pawn_key = 0;
    std::array<uint64_t,2> non_pawn_keys{};
    std::array<int,4> castle_rook_squares{{7,0,63,56}};
    int castle_king_to = NO_SQ;
    int castle_rook_from = NO_SQ;
    int castle_rook_to = NO_SQ;
    int castle_rook_piece = 0;
    bool null_move = false;
};

// Bitboard attack primitives are defined with the magic tables below. Declare
// them here so Board::attacked() can use the same fast attack backend.
uint64_t rook_attacks_bb(int sq, uint64_t occ);
uint64_t bishop_attacks_bb(int sq, uint64_t occ);
uint64_t knight_attacks_bb(int sq);
uint64_t king_attacks_bb(int sq);
uint64_t pawn_attacks_bb(uint64_t pawns, int side);

class Board {
public:
    // The mailbox remains the canonical square-to-piece representation for
    // notation and compatibility. These bitboards are maintained incrementally
    // alongside it and are the fast source for piece sets and occupancy.
    std::array<int,64> sq{};
    std::array<std::array<uint64_t,6>,2> piece_bb{}; // [colour][piece type]
    std::array<uint64_t,2> colour_bb{};
    uint64_t occupied = 0;
    bool white_to_move = true;
    int rights = 0; // WK=1, WQ=2, BK=4, BQ=8
    int ep = NO_SQ;
    int halfmove = 0;
    int fullmove = 1;
    uint64_t key = 0;
    uint64_t pawn_key = 0;
    std::array<uint64_t,2> non_pawn_keys{};
    // [white king-side, white queen-side, black king-side, black queen-side]
    std::array<int,4> castle_rook_squares{{7,0,63,56}};
    std::vector<uint64_t> key_history;
    // Committed and temporarily searched moves share this stack. Every do_move
    // pushes one entry and every matching undo_move removes it, leaving only
    // the UCI position's actual game line when search has unwound.
    std::vector<Move> move_history;
    std::string history_start_fen;

    Board() { move_history.reserve(MAX_PLY); set_startpos(); }

    // Update mailbox and all derived bitboards as one operation. Every board
    // mutation in search, SEE, move generation and make/unmake must use this.
    void set_piece(int s, int pc) {
        assert(s >= 0 && s < 64);
        const uint64_t bit = 1ULL << s;
        const int old = sq[s];
        if (old) {
            const int oldColour = colour_of(old), oldType = type_of(old);
            piece_bb[oldColour][oldType] &= ~bit;
            colour_bb[oldColour] &= ~bit;
            occupied &= ~bit;
        }
        sq[s] = pc;
        if (pc) {
            const int colour = colour_of(pc), type = type_of(pc);
            piece_bb[colour][type] |= bit;
            colour_bb[colour] |= bit;
            occupied |= bit;
        }
    }

    void rebuild_bitboards() {
        piece_bb = {};
        colour_bb = {};
        occupied = 0;
        for (int s = 0; s < 64; ++s) {
            const int pc = sq[s];
            if (!pc) continue;
            const uint64_t bit = 1ULL << s;
            const int colour = colour_of(pc), type = type_of(pc);
            piece_bb[colour][type] |= bit;
            colour_bb[colour] |= bit;
            occupied |= bit;
        }
    }

    bool bitboards_consistent() const {
        std::array<std::array<uint64_t,6>,2> expectedPieces{};
        std::array<uint64_t,2> expectedColours{};
        uint64_t expectedOccupied = 0;
        for (int s = 0; s < 64; ++s) {
            const int pc = sq[s];
            if (!pc) continue;
            const uint64_t bit = 1ULL << s;
            const int colour = colour_of(pc), type = type_of(pc);
            expectedPieces[colour][type] |= bit;
            expectedColours[colour] |= bit;
            expectedOccupied |= bit;
        }
        return piece_bb == expectedPieces && colour_bb == expectedColours && occupied == expectedOccupied
            && (colour_bb[WHITE] & colour_bb[BLACK]) == 0
            && (colour_bb[WHITE] | colour_bb[BLACK]) == occupied;
    }

    void set_startpos() {
        sq.fill(0);
        const int back[8] = {ROOK, KNIGHT, BISHOP, QUEEN, KING, BISHOP, KNIGHT, ROOK};
        for (int f=0; f<8; ++f) {
            sq[square(f,0)] = make_piece(back[f], WHITE);
            sq[square(f,1)] = make_piece(PAWN, WHITE);
            sq[square(f,6)] = make_piece(PAWN, BLACK);
            sq[square(f,7)] = make_piece(back[f], BLACK);
        }
        rebuild_bitboards();
        white_to_move = true; rights = 15; castle_rook_squares={{7,0,63,56}}; ep = NO_SQ; halfmove = 0; fullmove = 1;
        refresh_key(); key_history.clear(); key_history.push_back(key);
        move_history.clear();
        history_start_fen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
    }

    bool set_fen(const std::string& fenText) {
        // Match Java FEN.parse(String): split on a literal single space, retain
        // interior empty fields, discard trailing empty fields, and accept 4-6
        // fields only. istringstream tokenization is deliberately not used
        // because it would accept tabs and repeated whitespace Java rejects.
        if (fenText.empty()) return false;
        std::vector<std::string> parts;
        size_t begin = 0;
        for (size_t i = 0; i <= fenText.size(); ++i) {
            if (i == fenText.size() || fenText[i] == ' ') {
                parts.push_back(fenText.substr(begin, i - begin));
                begin = i + 1;
            }
        }
        while (!parts.empty() && parts.back().empty()) parts.pop_back();
        if (parts.size() < 4 || parts.size() > 6) return false;

        const std::string& placement = parts[0];
        const std::string& stm = parts[1];
        const std::string& cast = parts[2];
        const std::string& epsq = parts[3];
        if (stm != "w" && stm != "b") return false;

        // Java validates exactly eight ranks, no consecutive digits, exactly
        // eight squares per rank, only legal piece letters, and one king each.
        int slashCount = static_cast<int>(std::count(placement.begin(), placement.end(), '/'));
        if (slashCount != 7) return false;
        std::array<int, 8> rankWidths{};
        int rankIndex = 0, whiteKings = 0, blackKings = 0;
        bool previousDigit = false;
        for (char c : placement) {
            if (c == '/') {
                if (rankIndex >= 7 || rankWidths[rankIndex] != 8) return false;
                ++rankIndex;
                previousDigit = false;
                continue;
            }
            if (c >= '1' && c <= '8') {
                if (previousDigit) return false;
                rankWidths[rankIndex] += c - '0';
                previousDigit = true;
            } else {
                const char lower = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
                if (lower != 'p' && lower != 'n' && lower != 'b' && lower != 'r' && lower != 'q' && lower != 'k') return false;
                ++rankWidths[rankIndex];
                previousDigit = false;
                if (c == 'K') ++whiteKings;
                if (c == 'k') ++blackKings;
            }
            if (rankWidths[rankIndex] > 8) return false;
        }
        if (rankIndex != 7 || rankWidths[7] != 8 || whiteKings != 1 || blackKings != 1) return false;

        // These expressions mirror FEN.FenPatterns rather than imposing
        // additional chess-legality rules.
        bool sawLower = false;
        if (cast == "-") {
            // no rights
        } else {
            // Java's castling regex also accepts the empty string because both
            // character groups use *, so an empty fourth field is source-valid.
            for (char c : cast) {
                const bool upper = (c >= 'A' && c <= 'H') || c == 'K' || c == 'Q';
                const bool lower = (c >= 'a' && c <= 'h') || c == 'k' || c == 'q';
                if (upper) { if (sawLower) return false; }
                else if (lower) sawLower = true;
                else return false;
            }
        }
        if (epsq != "-" && !(epsq.size() == 2 && epsq[0] >= 'a' && epsq[0] <= 'h' && (epsq[1] == '3' || epsq[1] == '6'))) return false;

        auto parse_java_int = [](const std::string& value, int fallback, int& out) {
            if (value.empty()) { out = fallback; return true; }
            for (char c : value) if (c < '0' || c > '9') return false;
            int parsed = 0;
            auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
            if (result.ec != std::errc{} || result.ptr != value.data() + value.size()) return false;
            out = parsed;
            return true;
        };
        int hm = 0, fm = 0;
        if (parts.size() > 4 && !parse_java_int(parts[4], 0, hm)) return false;
        if (parts.size() > 5 && !parse_java_int(parts[5], 0, fm)) return false;

        sq.fill(0);
        int r = 7, f = 0;
        for (char c : placement) {
            if (c == '/') { --r; f = 0; continue; }
            if (c >= '1' && c <= '8') { f += c - '0'; continue; }
            const int colour = std::isupper(static_cast<unsigned char>(c)) ? WHITE : BLACK;
            const char q = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            const int type = q=='p'?PAWN:q=='n'?KNIGHT:q=='b'?BISHOP:q=='r'?ROOK:q=='q'?QUEEN:KING;
            sq[square(f++, r)] = make_piece(type, colour);
        }
        rebuild_bitboards();
        white_to_move = stm == "w";
        rights = 0;
        castle_rook_squares = {{NO_SQ, NO_SQ, NO_SQ, NO_SQ}};
        if (cast != "-") {
            const int wk = king_square(WHITE), bk = king_square(BLACK);
            auto findJavaRook = [&](int side, bool kingSide) -> int {
                const int rank = side == WHITE ? 0 : 7;
                std::vector<int> rooks;
                for (int file = 0; file < 8; ++file) {
                    const int candidate = square(file, rank);
                    if (sq[candidate] == make_piece(ROOK, side)) rooks.push_back(candidate);
                }
                if (rooks.empty()) return NO_SQ;
                return kingSide ? rooks.back() : rooks.front();
            };
            for (char ch : cast) {
                int idx = -1, rookSq = NO_SQ;
                if (ch == 'K') { idx = CASTLE_WK; rookSq = findJavaRook(WHITE, true); }
                else if (ch == 'Q') { idx = CASTLE_WQ; rookSq = findJavaRook(WHITE, false); }
                else if (ch == 'k') { idx = CASTLE_BK; rookSq = findJavaRook(BLACK, true); }
                else if (ch == 'q') { idx = CASTLE_BQ; rookSq = findJavaRook(BLACK, false); }
                else if (ch >= 'A' && ch <= 'H') {
                    if (wk == NO_SQ) return false;
                    const int file = ch - 'A';
                    idx = file < file_of(wk) ? CASTLE_WQ : CASTLE_WK;
                    rookSq = square(file, 0);
                } else if (ch >= 'a' && ch <= 'h') {
                    if (bk == NO_SQ) return false;
                    const int file = ch - 'a';
                    idx = file < file_of(bk) ? CASTLE_BQ : CASTLE_BK;
                    rookSq = square(file, 7);
                }
                if (idx < 0 || rookSq == NO_SQ) return false;
                // Java's Shredder-FEN branch records the indicated origin even
                // when no rook occupies it; KQkq uses findRook() and requires
                // at least one rook on that colour's home rank.
                if ((ch == 'K' || ch == 'Q' || ch == 'k' || ch == 'q') && rookSq == NO_SQ) return false;
                castle_rook_squares[idx] = rookSq;
                rights |= CASTLE_BITS[idx];
            }
        }
        ep = NO_SQ;
        if (epsq != "-") {
            int parsedEp = NO_SQ;
            if (!parse_square(epsq, parsedEp)) return false;
            // Java stores only the file; the rank is derived from side-to-move.
            ep = square(file_of(parsedEp), white_to_move ? 5 : 2);
        }
        halfmove = hm;
        fullmove = fm;
        refresh_key();
        key_history.clear(); key_history.push_back(key);
        move_history.clear(); history_start_fen = fen();
        return true;
    }

    std::string fen() const {
        std::ostringstream o;
        for (int r=7;r>=0;--r) {
            int empty=0;
            for (int f=0;f<8;++f) {
                int pc=sq[square(f,r)];
                if (!pc) { ++empty; continue; }
                if (empty) { o<<empty; empty=0; }
                static const char* chars=" pnbrqk";
                char c=chars[type_of(pc)+1]; if (colour_of(pc)==WHITE) c=static_cast<char>(std::toupper(c)); o<<c;
            }
            if (empty) o<<empty;
            if (r) o<<'/';
        }
        o << (white_to_move?" w ":" b ");
        if (!rights) o<<'-'; else {
            for(int idx=0;idx<4;++idx)if(rights&CASTLE_BITS[idx]){
                if(UCI_CHESS960){char file=static_cast<char>('a'+file_of(castle_rook_squares[idx]));if(idx<2)file=static_cast<char>(std::toupper(static_cast<unsigned char>(file)));o<<file;}
                else {static const char notation[4]={'K','Q','k','q'};o<<notation[idx];}
            }
        }
        o<<' '<<(ep==NO_SQ?"-":sq_name(ep))<<' '<<halfmove<<' '<<fullmove; return o.str();
    }

    // Java UCI's `fen` command calls FEN.fromBoard(), whose full-move field
    // is derived from Board.getPly() (moves made since this Board was created),
    // not from the full-move number parsed from the starting FEN. Keep fen()
    // unchanged for internal history/PGN preservation and mirror that public
    // command behavior here.
    std::string fen_for_uci() const {
        std::string result = fen();
        const size_t lastSpace = result.rfind(' ');
        if (lastSpace == std::string::npos) return result;
        const size_t previousSpace = result.rfind(' ', lastSpace - 1);
        if (previousSpace == std::string::npos) return result;
        result.replace(lastSpace + 1, std::string::npos,
                       std::to_string(1 + move_history.size() / 2));
        // FEN.fromBoard() reconstructs the target rank from the side to move:
        // rank 3 when white is to move and rank 6 when black is to move.
        // This intentionally mirrors Java's conversion behavior, even though
        // it differs from the conventional FEN target after a double push.
        const size_t epEnd = previousSpace;
        const size_t epStart = result.rfind(' ', epEnd - 1);
        if (epStart != std::string::npos) {
            const std::string epText = ep == NO_SQ ? "-" :
                std::string(1, static_cast<char>('a' + file_of(ep))) + (white_to_move ? "3" : "6");
            result.replace(epStart + 1, epEnd - epStart - 1, epText);
        }
        return result;
    }

    int java_castle_flags() const {
        int flags=0;
        if(rights&CASTLE_BITS[CASTLE_WK]) flags|=0x04;
        if(rights&CASTLE_BITS[CASTLE_WQ]) flags|=0x08;
        if(rights&CASTLE_BITS[CASTLE_BK]) flags|=0x01;
        if(rights&CASTLE_BITS[CASTLE_BQ]) flags|=0x02;
        return flags;
    }

    // XOR one piece's Zobrist contribution into all applicable keys.
    void xor_piece_key(int pc, int s) {
        if(!pc || s<0 || s>=64) return;
        const uint64_t pieceKey=Z.piece[pc][s];
        key ^= pieceKey;
        const int type=type_of(pc), side=colour_of(pc);
        if(type==PAWN) pawn_key ^= pieceKey;
        else non_pawn_keys[side] ^= pieceKey; // Java includes kings in non-pawn correction keys.
    }

    // The non-piece portion of the main key. XOR before and after changing
    // side-to-move, castling rights or en-passant state.
    void xor_state_key() {
        if(white_to_move) key ^= Z.side;
        key ^= Z.castle[java_castle_flags()];
        key ^= Z.ep[ep==NO_SQ?0:file_of(ep)+1];
    }

    // Full-scan oracle retained for initialization and independent verification.
    void refresh_key() {
        key=0; pawn_key=0; non_pawn_keys={};
        for(int s=0;s<64;++s) if(sq[s]) xor_piece_key(sq[s],s);
        xor_state_key();
    }

    int king_square(int colour) const {
        const uint64_t kings = piece_bb[colour][KING];
        return kings ? __builtin_ctzll(kings) : NO_SQ;
    }
    int count_piece(int colour, int type) const {
        return popcount64(piece_bb[colour][type]);
    }
    bool has_non_pawn_material(int colour) const {
        return (piece_bb[colour][KNIGHT] | piece_bb[colour][BISHOP] |
                piece_bb[colour][ROOK] | piece_bb[colour][QUEEN]) != 0;
    }
    // Return whether `target` is attacked by `by`, using reverse pawn masks,
    // symmetric leaper masks and the shared magic-slider attack tables.
    bool attacked(int target, int by) const {
        if(target<0 || target>=64 || (by!=WHITE && by!=BLACK)) return false;
        const uint64_t targetBit=uint64_t{1}<<target;
        const uint64_t reversePawnOrigins=pawn_attacks_bb(targetBit,1-by);
        if(reversePawnOrigins & piece_bb[by][PAWN]) return true;
        if(knight_attacks_bb(target) & piece_bb[by][KNIGHT]) return true;
        if(king_attacks_bb(target) & piece_bb[by][KING]) return true;
        const uint64_t diagonal=bishop_attacks_bb(target,occupied) &
            (piece_bb[by][BISHOP] | piece_bb[by][QUEEN]);
        if(diagonal) return true;
        const uint64_t orthogonal=rook_attacks_bb(target,occupied) &
            (piece_bb[by][ROOK] | piece_bb[by][QUEEN]);
        return orthogonal!=0;
    }
    bool in_check(int colour=-1) const { if(colour<0) colour=white_to_move?WHITE:BLACK; int k=king_square(colour); return attacked(k,1-colour); }

    Undo do_move(Move m) {
        Undo u; u.move=m; u.rights=rights; u.ep=ep; u.halfmove=halfmove; u.fullmove=fullmove;
        u.key=key; u.pawn_key=pawn_key; u.non_pawn_keys=non_pawn_keys; u.castle_rook_squares=castle_rook_squares;
        int us=white_to_move?WHITE:BLACK; int from=m.from(),to=m.to();
        u.moving=sq[from];
        xor_state_key(); // remove old side/castling/en-passant contribution
        if (m.castle()) {
            const int rookOrigin=castle_rook_squares[2*us+(file_of(to)>file_of(from)?0:1)];
            xor_piece_key(u.moving, from);
            xor_piece_key(sq[rookOrigin], rookOrigin);
            const int rank=us==WHITE?0:7;
            const bool kingSide=file_of(to)>file_of(from); // Chess960 UCI target is rook origin; standard target is king destination.
            const int idx=2*us+(kingSide?0:1);
            const int rookFrom=castle_rook_squares[idx];
            u.castle_king_to=square(kingSide?6:2,rank);
            u.castle_rook_from=rookFrom;
            u.castle_rook_to=square(kingSide?5:3,rank);
            u.castle_rook_piece=(rookFrom>=0&&rookFrom<64)?sq[rookFrom]:0;
            u.captured_sq=NO_SQ; u.captured=0;
            // Clear both origins before placing either piece. This handles all
            // Chess960 overlap cases (king/rook may start on their destination squares).
            set_piece(from, 0);
            if(rookFrom>=0&&rookFrom<64) set_piece(rookFrom, 0);
            set_piece(u.castle_king_to, u.moving);
            set_piece(u.castle_rook_to, u.castle_rook_piece);
            xor_piece_key(u.moving, u.castle_king_to);
            xor_piece_key(u.castle_rook_piece, u.castle_rook_to);
        } else {
            u.captured_sq=m.ep()?to+(us==WHITE?-8:8):to;
            u.captured=sq[u.captured_sq];
            xor_piece_key(u.moving, from);
            xor_piece_key(u.captured, u.captured_sq);
            set_piece(from, 0);
            if(m.ep()) set_piece(u.captured_sq, 0);
            int placed=m.promotion()?make_piece(m.promo_type(),us):u.moving;
            set_piece(to, placed);
            xor_piece_key(placed, to);
        }
        if(type_of(u.moving)==KING) rights &= us==WHITE?~3:~12;
        // Any rook move or capture on a designated rook origin revokes that right.
        for(int idx=0;idx<4;++idx) {
            const int rookSq=castle_rook_squares[idx];
            if((rights&CASTLE_BITS[idx]) && (from==rookSq || (!m.castle() && u.captured_sq==rookSq)))
                rights &= ~CASTLE_BITS[idx];
        }
        ep=NO_SQ; if(m.flag()==DOUBLE_PUSH) ep=(from+to)/2;
        if(type_of(u.moving)==PAWN||u.captured) halfmove=0; else ++halfmove;
        if(us==BLACK) ++fullmove;
        white_to_move=!white_to_move;
        xor_state_key();
        key_history.push_back(key);
        move_history.push_back(m);
        return u;
    }

    Undo do_null() {
        Undo u; u.null_move=true; u.rights=rights; u.ep=ep; u.halfmove=halfmove; u.fullmove=fullmove;
        u.key=key; u.pawn_key=pawn_key; u.non_pawn_keys=non_pawn_keys; u.castle_rook_squares=castle_rook_squares;
        // Calvin's Java Board.makeNullMove() clears en-passant and resets the
        // fifty-move clock to zero while leaving the full-move number unchanged.
        // Keeping the previous halfmove clock here changes NNUE scaling in
        // null-move subtrees and can cause one-centipawn search divergences.
        xor_state_key();
        ep=NO_SQ; halfmove=0; white_to_move=!white_to_move;
        xor_state_key();
        return u;
    }

    void undo_move(const Undo& u) {
        if(!u.null_move && !key_history.empty()) key_history.pop_back();
        if(!u.null_move && !move_history.empty()) move_history.pop_back();
        white_to_move=!white_to_move;
        rights=u.rights; ep=u.ep; halfmove=u.halfmove; fullmove=u.fullmove; key=u.key;
        pawn_key=u.pawn_key; non_pawn_keys=u.non_pawn_keys; castle_rook_squares=u.castle_rook_squares;
        if(u.null_move) return;
        int from=u.move.from(),to=u.move.to();
        if(u.move.castle()) {
            set_piece(u.castle_king_to, 0);
            set_piece(u.castle_rook_to, 0);
            set_piece(from, u.moving);
            set_piece(u.castle_rook_from, u.castle_rook_piece);
        } else {
            set_piece(from, u.moving);
            set_piece(to, 0);
            if(u.captured) set_piece(u.captured_sq, u.captured);
        }
    }

    bool drawn() const {
        if(halfmove>=100) return true;
        if(key_history.size()>1) {
            // Calvin's Java search uses an effective-draw rule: one prior
            // occurrence of the current key is sufficient. Do not wait for
            // a second prior occurrence (threefold repetition).
            const int start=std::max(0,static_cast<int>(key_history.size())-1-halfmove);
            for(int i=static_cast<int>(key_history.size())-3;i>=start;i-=2)
                if(key_history[i]==key) return true;
        }
        int material=0, knights=0, bishops=0; int bishopColour=-1; bool sameBishopColour=true;
        for(int s=0;s<64;++s) if(sq[s]) { int t=type_of(sq[s]); if(t==PAWN||t==ROOK||t==QUEEN) return false; if(t==KNIGHT) ++knights; if(t==BISHOP){++bishops;int c=(file_of(s)+rank_of(s))&1;if(bishopColour<0)bishopColour=c;else if(c!=bishopColour)sameBishopColour=false;} if(t==KNIGHT||t==BISHOP) ++material; }
        return material<=1 || (knights==0 && bishops>0 && sameBishopColour);
    }
};

// Stage 42 regression: validate incremental bitboards through ordinary moves,
// captures, en-passant, promotions, Chess960-compatible castling and undo.
bool verify_board_bitboards(std::string& reason) {
    auto check = [&](const Board& b, const char* where) {
        if (b.bitboards_consistent()) return true;
        reason = std::string("bitboard/mailbox mismatch at ") + where;
        return false;
    };
    Board b;
    if (!check(b, "start position")) return false;
    const Move opening[] = {Move(12,28), Move(52,36), Move(6,21), Move(57,42)};
    std::vector<Undo> undos;
    for (Move m : opening) {
        undos.push_back(b.do_move(m));
        if (!check(b, "ordinary move")) return false;
    }
    while (!undos.empty()) { b.undo_move(undos.back()); undos.pop_back(); if (!check(b, "ordinary undo")) return false; }

    struct Fixture { const char* fen; Move move; const char* label; };
    const Fixture fixtures[] = {
        {"r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1", Move(4,6,CASTLING), "castling"},
        {"4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1", Move(36,43,EN_PASSANT), "en-passant"},
        {"4k3/P7/8/8/8/8/8/4K3 w - - 0 1", Move(48,56,PROMOTE_Q), "promotion"}
    };
    for (const Fixture& fixture : fixtures) {
        if (!b.set_fen(fixture.fen) || !check(b, fixture.label)) {
            if (reason.empty()) reason = std::string("failed to load ") + fixture.label + " fixture";
            return false;
        }
        const Undo undo = b.do_move(fixture.move);
        if (!check(b, fixture.label)) return false;
        b.undo_move(undo);
        if (!check(b, (std::string(fixture.label) + " undo").c_str())) return false;
    }
    const Undo nullUndo = b.do_null();
    if (!check(b, "null move")) return false;
    b.undo_move(nullUndo);
    if (!check(b, "null undo")) return false;
    Board copy = b;
    if (!check(copy, "board copy")) return false;
    reason = "incremental piece, colour and occupancy bitboards match mailbox across move/undo fixtures";
    return true;
}

std::vector<Move> generate_legal(Board& board, bool capturesOnly);

// Stage 43 regression: compare incrementally maintained main/pawn/non-pawn
// hashes with the independent full-board rebuild after every transition.
bool verify_incremental_hashes(std::string& reason) {
    auto check = [&](const Board& board, const char* where) {
        Board rebuilt = board;
        rebuilt.refresh_key();
        if (board.key != rebuilt.key || board.pawn_key != rebuilt.pawn_key ||
            board.non_pawn_keys != rebuilt.non_pawn_keys) {
            reason = std::string("incremental/full hash mismatch at ") + where;
            return false;
        }
        return true;
    };
    Board board;
    if (!check(board, "start position")) return false;
    const struct Fixture { const char* fen; Move move; const char* label; } fixtures[] = {
        {"r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1", Move(4,6,CASTLING), "orthodox castling"},
        {"4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1", Move(36,43,EN_PASSANT), "en-passant"},
        {"4k3/P7/8/8/8/8/8/4K3 w - - 0 1", Move(48,56,PROMOTE_Q), "promotion"},
        {"4k3/8/8/8/8/8/p7/R3K3 w - - 0 1", Move(0,8), "capture"},
        {"4k3/8/8/8/8/8/8/6KR w H - 0 1", Move(6,7,CASTLING), "Chess960 king-stays castling"}
    };
    for (const Fixture& fixture : fixtures) {
        if (!board.set_fen(fixture.fen) || !check(board, fixture.label)) {
            if (reason.empty()) reason = std::string("could not load ") + fixture.label;
            return false;
        }
        Undo undo = board.do_move(fixture.move);
        if (!check(board, fixture.label)) return false;
        board.undo_move(undo);
        if (!check(board, (std::string(fixture.label) + " undo").c_str())) return false;
    }

    Undo nullUndo = board.do_null();
    if (!check(board, "null move")) return false;
    board.undo_move(nullUndo);
    if (!check(board, "null undo")) return false;

    // Deterministic legal playout exercises ordinary moves, captures, changing
    // castling/EP state and long make/unmake chains without relying on RNG APIs.
    board.set_startpos();
    std::vector<Undo> history;
    uint64_t seed = 0x6a09e667f3bcc909ULL;
    for (int ply=0; ply<320; ++ply) {
        auto moves = generate_legal(board, false);
        if (moves.empty()) break;
        seed ^= seed << 13; seed ^= seed >> 7; seed ^= seed << 17;
        Move move = moves[seed % moves.size()];
        history.push_back(board.do_move(move));
        if (!check(board, "deterministic legal playout")) return false;
    }
    while (!history.empty()) {
        board.undo_move(history.back());
        history.pop_back();
        if (!check(board, "deterministic playout undo")) return false;
    }
    reason = "main, pawn and both non-pawn hashes match full rebuild across special moves, null move and up-to-320-ply make/unmake";
    return true;
}

// Classify quiet checking moves for Calvin's noisy move stage. The board is
// restored exactly, including hash history, before this helper returns.
bool move_gives_check(Board& board, Move move) {
    Undo undo = board.do_move(move);
    const bool givesCheck = board.in_check();
    board.undo_move(undo);
    return givesCheck;
}

bool castle_path_legal(const Board& b, Move m, int us) {
    const int from=m.from(), to=m.to();
    const int rank=us==WHITE?0:7;
    if(rank_of(from)!=rank || type_of(b.sq[from])!=KING || colour_of(b.sq[from])!=us) return false;
    const bool kingSide=file_of(to)>file_of(from);
    const int idx=2*us+(kingSide?0:1);
    if(!(b.rights&CASTLE_BITS[idx])) return false;
    const int rookFrom=b.castle_rook_squares[idx];
    if(rookFrom<0||rookFrom>=64||rank_of(rookFrom)!=rank||b.sq[rookFrom]!=make_piece(ROOK,us)) return false;
    const int kingTo=square(kingSide?6:2,rank);
    const int rookTo=square(kingSide?5:3,rank);

    auto clear_line=[&](int a,int z)->bool {
        int af=file_of(a), zf=file_of(z), step=(zf>af)?1:(zf<af?-1:0);
        if(step==0) return true;
        for(int f=af+step;;f+=step) {
            const int sqr=square(f,rank);
            if(sqr!=from&&sqr!=rookFrom&&b.sq[sqr]) return false;
            if(f==zf) break;
        }
        return true;
    };
    if(!clear_line(from,kingTo)||!clear_line(rookFrom,rookTo)) return false;

    // The king may not start in check or cross an attacked square.
    const int step=(file_of(kingTo)>file_of(from))?1:(file_of(kingTo)<file_of(from)?-1:0);
    for(int f=file_of(from);;) {
        if(b.attacked(square(f,rank),1-us)) return false;
        if(f==file_of(kingTo)) break;
        f+=step;
    }
    return true;
}

enum class MoveGenFilter { ALL, NOISY, QUIET, CAPTURES_ONLY };

bool java_noisy_check_destination(const Board& b, Move m) {
    // Match MoveGenerator.getFilterMask(): NOISY includes captures plus direct
    // checking destinations for the moving piece. It intentionally does not
    // broaden the mask to every discovered-check move found by make/unmake.
    const int piece = b.sq[m.from()];
    if (!piece) return false;
    const int type = type_of(piece);
    const int us = b.white_to_move ? WHITE : BLACK;
    const int enemyKing = b.king_square(1 - us);
    if (enemyKing < 0 || enemyKing >= 64) return false;
    const int df = file_of(m.to()) - file_of(enemyKing);
    const int dr = rank_of(m.to()) - rank_of(enemyKing);
    const int adf = std::abs(df), adr = std::abs(dr);

    if (type == PAWN)
        return adf == 1 && dr == (us == WHITE ? -1 : 1);
    if (type == KNIGHT)
        return adf * adr == 2;
    if (type == KING)
        return false;

    const bool diagonal = adf == adr && adf != 0;
    const bool orthogonal = ((df == 0) != (dr == 0));
    if (type == BISHOP && !diagonal) return false;
    if (type == ROOK && !orthogonal) return false;
    if (type == QUEEN && !diagonal && !orthogonal) return false;
    if (type != BISHOP && type != ROOK && type != QUEEN) return false;

    const int stepFile = (df > 0) - (df < 0);
    const int stepRank = (dr > 0) - (dr < 0);
    int f = file_of(enemyKing) + stepFile;
    int r = rank_of(enemyKing) + stepRank;
    while (f != file_of(m.to()) || r != rank_of(m.to())) {
        if (b.sq[square(f, r)] != 0) return false;
        f += stepFile;
        r += stepRank;
    }
    return true;
}

// Stage 9: Java-equivalent magic slider attacks and mask-driven move generation.
using Bitboard = uint64_t;
constexpr Bitboard BB_ALL = ~Bitboard{0};
constexpr Bitboard FILE_A = 0x0101010101010101ULL;
constexpr Bitboard FILE_H = 0x8080808080808080ULL;
constexpr Bitboard RANK_1 = 0x00000000000000FFULL;
constexpr Bitboard RANK_4 = 0x00000000FF000000ULL;
constexpr Bitboard RANK_5 = 0x000000FF00000000ULL;
constexpr Bitboard RANK_8 = 0xFF00000000000000ULL;
inline Bitboard bb(int sq) { return Bitboard{1} << sq; }
inline Bitboard pop_lsb(Bitboard& b) { Bitboard x = b & (~b + 1); b ^= x; return x; }
inline int first_sq(Bitboard b) { return __builtin_ctzll(b); }

    static constexpr std::array<uint64_t,64> ROOK_MAGICS{{
        0x0080001020400080ULL, 0x0040001000200040ULL, 0x0080081000200080ULL, 0x0080040800100080ULL,
        0x0080020400080080ULL, 0x0080010200040080ULL, 0x0080008001000200ULL, 0x0080002040800100ULL,
        0x0000800020400080ULL, 0x0000400020005000ULL, 0x0000801000200080ULL, 0x0000800800100080ULL,
        0x0000800400080080ULL, 0x0000800200040080ULL, 0x0000800100020080ULL, 0x0000800040800100ULL,
        0x0000208000400080ULL, 0x0000404000201000ULL, 0x0000808010002000ULL, 0x0000808008001000ULL,
        0x0000808004000800ULL, 0x0000808002000400ULL, 0x0000010100020004ULL, 0x0000020000408104ULL,
        0x0000208080004000ULL, 0x0000200040005000ULL, 0x0000100080200080ULL, 0x0000080080100080ULL,
        0x0000040080080080ULL, 0x0000020080040080ULL, 0x0000010080800200ULL, 0x0000800080004100ULL,
        0x0000204000800080ULL, 0x0000200040401000ULL, 0x0000100080802000ULL, 0x0000080080801000ULL,
        0x0000040080800800ULL, 0x0000020080800400ULL, 0x0000020001010004ULL, 0x0000800040800100ULL,
        0x0000204000808000ULL, 0x0000200040008080ULL, 0x0000100020008080ULL, 0x0000080010008080ULL,
        0x0000040008008080ULL, 0x0000020004008080ULL, 0x0000010002008080ULL, 0x0000004081020004ULL,
        0x0000204000800080ULL, 0x0000200040008080ULL, 0x0000100020008080ULL, 0x0000080010008080ULL,
        0x0000040008008080ULL, 0x0000020004008080ULL, 0x0000800100020080ULL, 0x0000800041000080ULL,
        0x00FFFCDDFCED714AULL, 0x007FFCDDFCED714AULL, 0x003FFFCDFFD88096ULL, 0x0000040810002101ULL,
        0x0001000204080011ULL, 0x0001000204000801ULL, 0x0001000082000401ULL, 0x0001FFFAABFAD1A2ULL
    }};
    static constexpr std::array<uint64_t,64> BISHOP_MAGICS{{
        0x0002020202020200ULL, 0x0002020202020000ULL, 0x0004010202000000ULL, 0x0004040080000000ULL,
        0x0001104000000000ULL, 0x0000821040000000ULL, 0x0000410410400000ULL, 0x0000104104104000ULL,
        0x0000040404040400ULL, 0x0000020202020200ULL, 0x0000040102020000ULL, 0x0000040400800000ULL,
        0x0000011040000000ULL, 0x0000008210400000ULL, 0x0000004104104000ULL, 0x0000002082082000ULL,
        0x0004000808080800ULL, 0x0002000404040400ULL, 0x0001000202020200ULL, 0x0000800802004000ULL,
        0x0000800400A00000ULL, 0x0000200100884000ULL, 0x0000400082082000ULL, 0x0000200041041000ULL,
        0x0002080010101000ULL, 0x0001040008080800ULL, 0x0000208004010400ULL, 0x0000404004010200ULL,
        0x0000840000802000ULL, 0x0000404002011000ULL, 0x0000808001041000ULL, 0x0000404000820800ULL,
        0x0001041000202000ULL, 0x0000820800101000ULL, 0x0000104400080800ULL, 0x0000020080080080ULL,
        0x0000404040040100ULL, 0x0000808100020100ULL, 0x0001010100020800ULL, 0x0000808080010400ULL,
        0x0000820820004000ULL, 0x0000410410002000ULL, 0x0000082088001000ULL, 0x0000002011000800ULL,
        0x0000080100400400ULL, 0x0001010101000200ULL, 0x0002020202000400ULL, 0x0001010101000200ULL,
        0x0000410410400000ULL, 0x0000208208200000ULL, 0x0000002084100000ULL, 0x0000000020880000ULL,
        0x0000001002020000ULL, 0x0000040408020000ULL, 0x0004040404040000ULL, 0x0002020202020000ULL,
        0x0000104104104000ULL, 0x0000002082082000ULL, 0x0000000020841000ULL, 0x0000000000208800ULL,
        0x0000000010020200ULL, 0x0000000404080200ULL, 0x0000040404040400ULL, 0x0002020202020200ULL
    }};
    static constexpr std::array<int,64> ROOK_SHIFTS{{
        52, 53, 53, 53,
        53, 53, 53, 52,
        53, 54, 54, 54,
        54, 54, 54, 53,
        53, 54, 54, 54,
        54, 54, 54, 53,
        53, 54, 54, 54,
        54, 54, 54, 53,
        53, 54, 54, 54,
        54, 54, 54, 53,
        53, 54, 54, 54,
        54, 54, 54, 53,
        53, 54, 54, 54,
        54, 54, 54, 53,
        53, 54, 54, 53,
        53, 53, 53, 53
    }};
    static constexpr std::array<int,64> BISHOP_SHIFTS{{
        58, 59, 59, 59,
        59, 59, 59, 58,
        59, 59, 59, 59,
        59, 59, 59, 59,
        59, 59, 57, 57,
        57, 57, 59, 59,
        59, 59, 57, 55,
        55, 57, 59, 59,
        59, 59, 57, 55,
        55, 57, 59, 59,
        59, 59, 57, 57,
        57, 57, 59, 59,
        59, 59, 59, 59,
        59, 59, 59, 59,
        58, 59, 59, 59,
        59, 59, 59, 58
    }};

Bitboard slow_slider_attacks(int from, Bitboard occ, bool diagonal, bool orthogonal) {
    Bitboard attacks = 0;
    static constexpr int df[8] = {1,-1,0,0,1,1,-1,-1};
    static constexpr int dr[8] = {0,0,1,-1,1,-1,1,-1};
    for (int d=0; d<8; ++d) {
        if ((d < 4 && !orthogonal) || (d >= 4 && !diagonal)) continue;
        int f=file_of(from)+df[d], r=rank_of(from)+dr[d];
        while (f>=0 && f<8 && r>=0 && r<8) {
            const int to=square(f,r); attacks |= bb(to);
            if (occ & bb(to)) break;
            f+=df[d]; r+=dr[d];
        }
    }
    return attacks;
}

Bitboard magic_movement_mask(int from, bool diagonal) {
    Bitboard mask=0;
    static constexpr int df[8] = {1,-1,0,0,1,1,-1,-1};
    static constexpr int dr[8] = {0,0,1,-1,1,-1,1,-1};
    for(int d=0; d<8; ++d) {
        if((d<4 && diagonal) || (d>=4 && !diagonal)) continue;
        int f=file_of(from), r=rank_of(from);
        for(;;) {
            const int nf=f+df[d], nr=r+dr[d];
            const int nnf=nf+df[d], nnr=nr+dr[d];
            if(nf<0||nf>7||nr<0||nr>7||nnf<0||nnf>7||nnr<0||nnr>7) break;
            mask |= bb(square(nf,nr));
            f=nf; r=nr;
        }
    }
    return mask;
}

struct MagicEntry {
    Bitboard mask=0, magic=0;
    int shift=0;
    std::vector<Bitboard> attacks;
};

struct SliderMagicTables {
    std::array<MagicEntry,64> rook{}, bishop{};
    bool valid=true;
    SliderMagicTables() {
        for(int sq=0;sq<64;++sq) {
            build(rook[sq],sq,false,ROOK_MAGICS[sq],ROOK_SHIFTS[sq]);
            build(bishop[sq],sq,true,BISHOP_MAGICS[sq],BISHOP_SHIFTS[sq]);
        }
    }
    static void build(MagicEntry& e,int sq,bool diagonal,Bitboard magic,int shift) {
        e.mask=magic_movement_mask(sq,diagonal); e.magic=magic; e.shift=shift;
        const unsigned bits=static_cast<unsigned>(64-shift);
        e.attacks.assign(size_t{1}<<bits,0);
        Bitboard subset=0;
        do {
            const size_t index=static_cast<size_t>((subset*magic)>>shift);
            const Bitboard attack=slow_slider_attacks(sq,subset,diagonal,!diagonal);
            if(index>=e.attacks.size() || (e.attacks[index] && e.attacks[index]!=attack)) {
                // A collision is valid only when both blocker sets have identical attacks.
                // Store the marker in the table's validity flag through a separate check below.
                throw std::runtime_error("Calvin Java magic-number collision mismatch");
            }
            e.attacks[index]=attack;
            subset=(subset-e.mask)&e.mask;
        } while(subset!=0);
    }
    static Bitboard lookup(const MagicEntry& e,Bitboard occ) {
        const size_t index=static_cast<size_t>(((occ&e.mask)*e.magic)>>e.shift);
        return e.attacks[index];
    }
};

const SliderMagicTables& slider_magic_tables() {
    static const SliderMagicTables tables;
    return tables;
}

Bitboard rook_attacks_bb(int sq,Bitboard occ) {
    return SliderMagicTables::lookup(slider_magic_tables().rook[sq],occ);
}
Bitboard bishop_attacks_bb(int sq,Bitboard occ) {
    return SliderMagicTables::lookup(slider_magic_tables().bishop[sq],occ);
}
Bitboard knight_attacks_bb(int sq) {
    Bitboard a=0; int f=file_of(sq),r=rank_of(sq);
    static constexpr int df[8]={1,2,2,1,-1,-2,-2,-1};
    static constexpr int dr[8]={2,1,-1,-2,-2,-1,1,2};
    for(int i=0;i<8;++i){int x=f+df[i],y=r+dr[i];if(x>=0&&x<8&&y>=0&&y<8)a|=bb(square(x,y));}
    return a;
}
Bitboard king_attacks_bb(int sq) {
    Bitboard a=0; int f=file_of(sq),r=rank_of(sq);
    for(int df=-1;df<=1;++df)for(int dr=-1;dr<=1;++dr)if(df||dr){int x=f+df,y=r+dr;if(x>=0&&x<8&&y>=0&&y<8)a|=bb(square(x,y));}
    return a;
}
Bitboard pawn_attacks_bb(Bitboard pawns,int side) {
    return side==WHITE ? (((pawns<<7)&~FILE_H)|((pawns<<9)&~FILE_A))
                       : (((pawns>>9)&~FILE_H)|((pawns>>7)&~FILE_A));
}
Bitboard between_bb(int a,int b) {
    const int df=file_of(b)-file_of(a), dr=rank_of(b)-rank_of(a);
    if(a==b || !(df==0 || dr==0 || std::abs(df)==std::abs(dr))) return 0;
    const int sf=(df>0)-(df<0), sr=(dr>0)-(dr<0);
    Bitboard result=0; int f=file_of(a)+sf, r=rank_of(a)+sr;
    while(f!=file_of(b)||r!=rank_of(b)) { result|=bb(square(f,r)); f+=sf; r+=sr; }
    return result;
}

struct NativeMoveGenState {
    Bitboard ours[6]{}, theirs[6]{};
    Bitboard ourPieces=0, theirPieces=0, occupied=0;
    Bitboard checkers=0, pinMask=0;
    std::array<Bitboard,64> pinRays{};
    Bitboard captureMask=BB_ALL, pushMask=BB_ALL;
    int us=WHITE, them=BLACK, kingSq=0, checkersCount=0;
};

NativeMoveGenState init_movegen_state(const Board& b) {
    NativeMoveGenState st; st.us=b.white_to_move?WHITE:BLACK; st.them=1-st.us;
    for (int type = PAWN; type <= KING; ++type) {
        st.ours[type] = b.piece_bb[st.us][type];
        st.theirs[type] = b.piece_bb[st.them][type];
        st.ourPieces |= st.ours[type];
        st.theirPieces |= st.theirs[type];
    }
    st.occupied = b.occupied;
    st.kingSq=st.ours[KING]?first_sq(st.ours[KING]):0;

    // Java MoveGenerator.calculatePins(): locate compatible enemy sliders on
    // empty-board rays, then accept only a single friendly blocker and retain
    // the complete king-to-pinner ray (including the pinner square).
    Bitboard possiblePinners=0;
    possiblePinners |= rook_attacks_bb(st.kingSq,0) & (st.theirs[ROOK]|st.theirs[QUEEN]);
    possiblePinners |= bishop_attacks_bb(st.kingSq,0) & (st.theirs[BISHOP]|st.theirs[QUEEN]);
    while(possiblePinners) {
        const int pinner=first_sq(pop_lsb(possiblePinners));
        const Bitboard ray=between_bb(st.kingSq,pinner);
        if(ray & st.theirPieces) continue;
        const Bitboard friendlyBetween=ray & st.ourPieces;
        if(popcount64(friendlyBetween)==1) {
            const int pinned=first_sq(friendlyBetween);
            st.pinMask |= friendlyBetween;
            st.pinRays[pinned]=ray|bb(pinner);
        }
    }

    // Java MoveGenerator.calculateCheckers(): reverse pawn/knight attacks and
    // occupancy-aware slider attacks from the moving side's king.
    const Bitboard kingBit=bb(st.kingSq);
    st.checkers |= pawn_attacks_bb(kingBit,st.us) & st.theirs[PAWN];
    st.checkers |= knight_attacks_bb(st.kingSq) & st.theirs[KNIGHT];
    st.checkers |= bishop_attacks_bb(st.kingSq,st.occupied) & (st.theirs[BISHOP]|st.theirs[QUEEN]);
    st.checkers |= rook_attacks_bb(st.kingSq,st.occupied) & (st.theirs[ROOK]|st.theirs[QUEEN]);
    st.checkersCount=popcount64(st.checkers);
    return st;
}

Bitboard pawn_check_destination_mask(int enemyKing,int opponentSide) {
    // As in Java: Attacks.pawnAttacks(Bits.of(opponentKing), !white).
    return pawn_attacks_bb(bb(enemyKing),opponentSide);
}

Bitboard slider_filter_mask(const NativeMoveGenState& st,const Board& b,
                            MoveGenFilter filter,bool diagonal,bool orthogonal) {
    if(st.checkersCount>0) return st.captureMask|st.pushMask;
    if(filter==MoveGenFilter::ALL) return BB_ALL;
    if(filter==MoveGenFilter::CAPTURES_ONLY) return st.theirPieces;
    const int enemyKing=b.king_square(st.them);
    Bitboard mask=st.theirPieces;
    if(enemyKing>=0 && enemyKing<64) {
        if(diagonal) mask|=bishop_attacks_bb(enemyKing,st.occupied);
        if(orthogonal) mask|=rook_attacks_bb(enemyKing,st.occupied);
    }
    mask &= ~st.ourPieces;
    return filter==MoveGenFilter::NOISY ? mask : ~mask;
}

Bitboard pawn_filter_mask(const NativeMoveGenState& st,const Board& b,MoveGenFilter filter) {
    if(st.checkersCount>0) return st.captureMask|st.pushMask;
    if(filter==MoveGenFilter::ALL) return BB_ALL;
    if(filter==MoveGenFilter::CAPTURES_ONLY) return st.theirPieces;
    const int enemyKing=b.king_square(st.them);
    const Bitboard pawnChecks=(enemyKing>=0&&enemyKing<64)
        ? pawn_check_destination_mask(enemyKing,st.them) : 0;
    const Bitboard mask=(st.theirPieces|pawnChecks)&~st.ourPieces;
    return filter==MoveGenFilter::NOISY ? mask : ~mask;
}

Bitboard knight_filter_mask(const NativeMoveGenState& st,const Board& b,MoveGenFilter filter) {
    if(st.checkersCount>0) return st.captureMask|st.pushMask;
    if(filter==MoveGenFilter::ALL) return BB_ALL;
    if(filter==MoveGenFilter::CAPTURES_ONLY) return st.theirPieces;
    const int enemyKing=b.king_square(st.them);
    Bitboard mask=st.theirPieces;
    if(enemyKing>=0&&enemyKing<64) mask|=knight_attacks_bb(enemyKing);
    mask &= ~st.ourPieces;
    return filter==MoveGenFilter::NOISY ? mask : ~mask;
}

bool pinned_move_allowed(const NativeMoveGenState& st,int from,int to) {
    return !(st.pinMask&bb(from)) || (st.pinRays[from]&bb(to));
}

void apply_check_evasion_masks(NativeMoveGenState& st,const Board& b) {
    if(st.checkersCount!=1) return;
    st.captureMask=st.checkers;
    const int checker=first_sq(st.checkers);
    const int checkerType=type_of(b.sq[checker]);
    if(checkerType==BISHOP||checkerType==ROOK||checkerType==QUEEN)
        st.pushMask=between_bb(checker,st.kingSq);
    else st.pushMask=0;
}

// Stage 46: bounded caller-owned move output for hot search paths. 256 slots
// exceed the legal-move maximum; overflow throws rather than truncating moves.
class FixedMoveBuffer {
    static constexpr size_t CAPACITY = 256;
    std::array<Move, CAPACITY> moves_{};
    size_t size_ = 0;
public:
    void clear() noexcept { size_ = 0; }
    size_t size() const noexcept { return size_; }
    bool empty() const noexcept { return size_ == 0; }
    Move* begin() noexcept { return moves_.data(); }
    Move* end() noexcept { return moves_.data() + size_; }
    const Move* begin() const noexcept { return moves_.data(); }
    const Move* end() const noexcept { return moves_.data() + size_; }
    void push_back(Move move) {
        if (size_ >= CAPACITY) throw std::runtime_error("FixedMoveBuffer capacity exceeded");
        moves_[size_++] = move;
    }
    template<class... Args> void emplace_back(Args&&... args) {
        push_back(Move(std::forward<Args>(args)...));
    }
};

template<class MoveContainer>
void append_promotion_moves(MoveContainer& out,int from,int to) {
    out.emplace_back(from,to,PROMOTE_Q);
    out.emplace_back(from,to,PROMOTE_R);
    out.emplace_back(from,to,PROMOTE_B);
    out.emplace_back(from,to,PROMOTE_N);
}

template<class MoveContainer>
void append_en_passant_if_legal(Board& b,int from,int to,int us,MoveContainer& out) {
    const int capturedSquare=to+(us==WHITE?-8:8);
    if(to<0||to>=64||capturedSquare<0||capturedSquare>=64 ||
       b.sq[to]!=0 || b.sq[capturedSquare]!=make_piece(PAWN,1-us)) return;
    if(std::abs(file_of(to)-file_of(from))!=1 ||
       rank_of(to)-rank_of(from)!=(us==WHITE?1:-1)) return;
    Move move(from,to,EN_PASSANT);
    Undo undo=b.do_move(move);
    const bool legal=!b.in_check(us);
    b.undo_move(undo);
    if(legal) out.push_back(move);
}

template<class MoveContainer>
void generate_legal_filtered_into(Board& b, MoveGenFilter filter, MoveContainer& out) {
    out.clear();
    NativeMoveGenState st=init_movegen_state(b);
    const bool sideInCheck=st.checkersCount>0;
    if(filter==MoveGenFilter::QUIET && sideInCheck) return;

    // Java generates king moves before changing the all-squares capture/push
    // masks into single-check evasion masks.
    Bitboard kingTargets=king_attacks_bb(st.kingSq)&~st.ourPieces;
    if(!sideInCheck) {
        if(filter==MoveGenFilter::CAPTURES_ONLY||filter==MoveGenFilter::NOISY) kingTargets&=st.theirPieces;
        else if(filter==MoveGenFilter::QUIET) kingTargets&=~st.theirPieces;
    }
    const int kingFrom=st.kingSq;
    b.set_piece(kingFrom, 0);
    while(kingTargets) {
        const int to=first_sq(pop_lsb(kingTargets));
        if(!b.attacked(to,st.them)) out.emplace_back(kingFrom,to);
    }
    b.set_piece(kingFrom, make_piece(KING,st.us));

    if(st.checkersCount==2) return;
    apply_check_evasion_masks(st,b);
    const Bitboard evasionMask=st.captureMask|st.pushMask;

    // Pawns: Java's order is single pushes, double pushes, left/right captures,
    // promotions (Q/R/B/N), then left/right en-passant.
    const Bitboard pawns=st.ours[PAWN];
    const Bitboard pFilter=pawn_filter_mask(st,b,filter);
    if(pawns && pFilter) {
        if(filter!=MoveGenFilter::CAPTURES_ONLY) {
            Bitboard single=st.us==WHITE ? ((pawns<<8)&~st.occupied&~RANK_8)
                                           : ((pawns>>8)&~st.occupied&~RANK_1);
            single &= st.pushMask & pFilter;
            while(single) {
                const int to=first_sq(pop_lsb(single)); const int from=st.us==WHITE?to-8:to+8;
                if(pinned_move_allowed(st,from,to)) out.emplace_back(from,to);
            }
            // Java double moves are generated from the original pawn bitboard,
            // independently of the already filtered single-move destination set.
            Bitboard doubles=st.us==WHITE ? (((pawns<<8)&~st.occupied)<<8)&~st.occupied&RANK_4
                                             : (((pawns>>8)&~st.occupied)>>8)&~st.occupied&RANK_5;
            doubles &= st.pushMask & pFilter;
            while(doubles) {
                const int to=first_sq(pop_lsb(doubles)); const int from=st.us==WHITE?to-16:to+16;
                if(pinned_move_allowed(st,from,to)) out.emplace_back(from,to,DOUBLE_PUSH);
            }
        }
        if(filter!=MoveGenFilter::QUIET) {
            Bitboard left=st.us==WHITE ? ((pawns<<7)&~FILE_H&st.theirPieces&~RANK_8)
                                         : ((pawns>>9)&~FILE_H&st.theirPieces&~RANK_1);
            Bitboard right=st.us==WHITE ? ((pawns<<9)&~FILE_A&st.theirPieces&~RANK_8)
                                          : ((pawns>>7)&~FILE_A&st.theirPieces&~RANK_1);
            left &= st.captureMask & pFilter; right &= st.captureMask & pFilter;
            while(left) { const int to=first_sq(pop_lsb(left)); const int from=st.us==WHITE?to-7:to+9; if(pinned_move_allowed(st,from,to)) out.emplace_back(from,to); }
            while(right){ const int to=first_sq(pop_lsb(right));const int from=st.us==WHITE?to-9:to+7;if(pinned_move_allowed(st,from,to))out.emplace_back(from,to); }

            // Promotions intentionally bypass the general filter mask, matching
            // Java: CAPTURES_ONLY and NOISY include quiet promotions.
            Bitboard pushPromos=st.us==WHITE ? ((pawns<<8)&~st.occupied&RANK_8)
                                                : ((pawns>>8)&~st.occupied&RANK_1);
            pushPromos &= st.pushMask;
            while(pushPromos) { const int to=first_sq(pop_lsb(pushPromos));const int from=st.us==WHITE?to-8:to+8;if(pinned_move_allowed(st,from,to))append_promotion_moves(out,from,to); }
            Bitboard leftPromos=st.us==WHITE ? ((pawns<<7)&~FILE_H&st.theirPieces&RANK_8)
                                                : ((pawns>>9)&~FILE_H&st.theirPieces&RANK_1);
            Bitboard rightPromos=st.us==WHITE ? ((pawns<<9)&~FILE_A&st.theirPieces&RANK_8)
                                                 : ((pawns>>7)&~FILE_A&st.theirPieces&RANK_1);
            const Bitboard promoMask=st.captureMask|st.pushMask;
            leftPromos &= promoMask; rightPromos &= promoMask;
            while(leftPromos) {const int to=first_sq(pop_lsb(leftPromos));const int from=st.us==WHITE?to-7:to+9;if(pinned_move_allowed(st,from,to))append_promotion_moves(out,from,to);}
            while(rightPromos){const int to=first_sq(pop_lsb(rightPromos));const int from=st.us==WHITE?to-9:to+7;if(pinned_move_allowed(st,from,to))append_promotion_moves(out,from,to);}

            if(b.ep!=NO_SQ && rank_of(b.ep)==(st.us==WHITE?5:2)) {
                Bitboard sources=0; Bitboard scan=pawns;
                while(scan) { const int from=first_sq(pop_lsb(scan));
                    if(std::abs(file_of(b.ep)-file_of(from))==1 &&
                       rank_of(b.ep)-rank_of(from)==(st.us==WHITE?1:-1)) sources|=bb(from);
                }
                while(sources) {const int from=first_sq(pop_lsb(sources));append_en_passant_if_legal(b,from,b.ep,st.us,out);}
            }
        }
    }

    // Knights: pinned knights are excluded before enumerating attack masks.
    Bitboard knights=st.ours[KNIGHT]&~st.pinMask;
    const Bitboard nFilter=knight_filter_mask(st,b,filter);
    while(knights) {
        const int from=first_sq(pop_lsb(knights));
        Bitboard targets=knight_attacks_bb(from)&~st.ourPieces&evasionMask&nFilter;
        while(targets) {const int to=first_sq(pop_lsb(targets));out.emplace_back(from,to);}
    }

    // Sliders use Java's ALL path (bishops+queens diagonally, rooks+queens
    // orthogonally) and filtered path (bishops, rooks, queens).
    auto generateSliders=[&](Bitboard sliders,bool diagonal,bool orthogonal) {
        const Bitboard fMask=slider_filter_mask(st,b,filter,diagonal,orthogonal);
        while(sliders) {
            const int from=first_sq(pop_lsb(sliders));
            Bitboard targets=(diagonal?bishop_attacks_bb(from,st.occupied):0) |
                             (orthogonal?rook_attacks_bb(from,st.occupied):0);
            targets &= ~st.ourPieces;
            targets &= evasionMask & fMask;
            if(st.pinMask&bb(from)) targets &= st.pinRays[from];
            while(targets) {const int to=first_sq(pop_lsb(targets));out.emplace_back(from,to);}
        }
    };
    if(filter==MoveGenFilter::ALL) {
        generateSliders(st.ours[BISHOP]|st.ours[QUEEN],true,false);
        generateSliders(st.ours[ROOK]|st.ours[QUEEN],false,true);
    } else {
        generateSliders(st.ours[BISHOP],true,false);
        generateSliders(st.ours[ROOK],false,true);
        generateSliders(st.ours[QUEEN],true,true);
    }

    if((filter==MoveGenFilter::ALL||filter==MoveGenFilter::QUIET) && !sideInCheck) {
        for(int wing=0;wing<2;++wing) {
            const int idx=2*st.us+wing;
            if(!(b.rights&CASTLE_BITS[idx])) continue;
            const int rookFrom=b.castle_rook_squares[idx];
            if(rookFrom<0||rookFrom>=64) continue;
            if(UCI_CHESS960 && (st.pinMask&bb(rookFrom))) continue;
            const int kingTo=square(wing==0?6:2,st.us==WHITE?0:7);
            const int target=UCI_CHESS960?rookFrom:kingTo;
            Move castle(kingFrom,target,CASTLING);
            if(castle_path_legal(b,castle,st.us)) out.push_back(castle);
        }
    }

    // Preserve Java MoveGenerator traversal order directly; no post-generation sort.
}

std::vector<Move> generate_legal_filtered(Board& b, MoveGenFilter filter) {
    std::vector<Move> out; out.reserve(64);
    generate_legal_filtered_into(b, filter, out);
    return out;
}

bool verify_magic_slider_tables(std::string& reason) {
    const auto& tables=slider_magic_tables(); uint64_t cases=0;
    auto verify=[&](const MagicEntry& e,int sq,bool diagonal)->bool {
        Bitboard subset=0;
        do {
            const Bitboard expected=slow_slider_attacks(sq,subset,diagonal,!diagonal);
            const Bitboard actual=SliderMagicTables::lookup(e,subset);
            ++cases;
            if(actual!=expected) {std::ostringstream msg;msg<<"magic mismatch at square "<<sq<<" occupancy 0x"<<std::hex<<subset;reason=msg.str();return false;}
            subset=(subset-e.mask)&e.mask;
        } while(subset!=0);
        return true;
    };
    for(int sq=0;sq<64;++sq) if(!verify(tables.rook[sq],sq,false)||!verify(tables.bishop[sq],sq,true)) return false;
    // Explicit pin fixtures taken from Calvin's PinCalculatorTest corpus.
    struct PinCase { const char* fen; Bitboard expected; const char* label; };
    const PinCase pinCases[]={
        {"4nk2/5p2/8/8/8/2PP4/2K1N3/8 w - - 0 1",0,"no slider pin"},
        {"4k3/4r3/8/8/8/8/4P3/4K3 w - - 0 1",bb(12),"positive-file pawn pin"},
        {"5k2/4q3/4p3/8/8/8/8/4K3 w - - 0 1",0,"enemy blocker prevents pin"},
        {"4k3/4b3/8/8/8/8/4R3/4K3 b - - 0 1",bb(52),"negative-file bishop pin"},
        {"8/8/8/8/1k6/2q5/3QK3/8 b - - 0 1",bb(18),"diagonal queen pin"},
        {"8/3k4/3q4/3q4/3R4/3R4/3K4/8 w - - 0 1",0,"two friendly blockers prevent pin"}
    };
    Board test;
    for(const auto& fixture:pinCases) {
        if(!test.set_fen(fixture.fen)) {reason=std::string("invalid pin fixture: ")+fixture.label;return false;}
        const NativeMoveGenState st=init_movegen_state(test);
        if(st.pinMask!=fixture.expected) {
            std::ostringstream msg;msg<<"pin mask mismatch ("<<fixture.label<<"): got 0x"<<std::hex<<st.pinMask<<" expected 0x"<<fixture.expected;
            reason=msg.str();return false;
        }
    }

    // Checker and single-check evasion masks: slider checks can be captured or
    // blocked; knight checks can only be captured; double check admits king moves.
    if(!test.set_fen("4k3/8/8/8/8/8/4R3/4K3 b - - 0 1")) {reason="invalid slider-check fixture";return false;}
    NativeMoveGenState sliderCheck=init_movegen_state(test);
    if(sliderCheck.checkersCount!=1 || sliderCheck.checkers!=bb(12)) {reason="slider checker mask mismatch";return false;}
    apply_check_evasion_masks(sliderCheck,test);
    if(sliderCheck.captureMask!=bb(12) || sliderCheck.pushMask!=between_bb(12,60)) {reason="slider check capture/push masks mismatch";return false;}

    if(!test.set_fen("4k3/8/5N2/8/8/8/8/4K3 b - - 0 1")) {reason="invalid knight-check fixture";return false;}
    NativeMoveGenState knightCheck=init_movegen_state(test);
    if(knightCheck.checkersCount!=1 || knightCheck.checkers!=bb(45)) {reason="knight checker mask mismatch";return false;}
    apply_check_evasion_masks(knightCheck,test);
    if(knightCheck.captureMask!=bb(45) || knightCheck.pushMask!=0) {reason="knight check must have no push mask";return false;}

    if(!test.set_fen("4k3/8/8/1B6/8/8/4R3/4K3 b - - 0 1")) {reason="invalid double-check fixture";return false;}
    NativeMoveGenState doubleCheck=init_movegen_state(test);
    if(doubleCheck.checkersCount!=2) {reason="double-checker count mismatch";return false;}
    const auto doubleMoves=generate_legal_filtered(test,MoveGenFilter::ALL);
    for(const Move move:doubleMoves) if(type_of(test.sq[move.from()])!=KING) {reason="non-king move emitted in double check";return false;}

    std::ostringstream msg;msg<<cases<<" exhaustive rook/bishop blocker subsets and pin/check/evasion fixtures validated";reason=msg.str();return true;
}

// Stage 44 regression: compare the bitboard attack query against the former
// mailbox/ray implementation for every target square and both attacking sides.
bool verify_bitboard_attacks(std::string& reason) {
    auto mailbox_reference=[](const Board& board,int target,int by)->bool {
        if(target<0 || target>=64) return false;
        const int tf=file_of(target), tr=rank_of(target);
        const int pawnRank=tr+(by==WHITE?-1:1);
        for(int df : {-1,1}) {
            const int f=tf+df;
            if(f>=0&&f<8&&pawnRank>=0&&pawnRank<8&&
               board.sq[square(f,pawnRank)]==make_piece(PAWN,by)) return true;
        }
        static const int nd[8][2]={{1,2},{2,1},{2,-1},{1,-2},{-1,-2},{-2,-1},{-2,1},{-1,2}};
        for(const auto& d:nd) {
            const int f=tf+d[0],r=tr+d[1];
            if(f>=0&&f<8&&r>=0&&r<8&&board.sq[square(f,r)]==make_piece(KNIGHT,by)) return true;
        }
        for(int df=-1;df<=1;++df) for(int dr=-1;dr<=1;++dr) if(df||dr) {
            const int f=tf+df,r=tr+dr;
            if(f>=0&&f<8&&r>=0&&r<8&&board.sq[square(f,r)]==make_piece(KING,by)) return true;
        }
        for(int df=-1;df<=1;++df) for(int dr=-1;dr<=1;++dr) if(df||dr) {
            int f=tf+df,r=tr+dr,dist=1;
            while(f>=0&&f<8&&r>=0&&r<8) {
                const int pc=board.sq[square(f,r)];
                if(pc) {
                    if(colour_of(pc)==by) {
                        const int type=type_of(pc);
                        if(type==QUEEN||(dist==1&&type==KING)||
                           ((df==0||dr==0)?type==ROOK:type==BISHOP)) return true;
                    }
                    break;
                }
                f+=df; r+=dr; ++dist;
            }
        }
        return false;
    };
    uint64_t checks=0;
    auto compare_position=[&](const Board& board,const char* label)->bool {
        for(int by=WHITE;by<=BLACK;++by) for(int target=0;target<64;++target) {
            const bool expected=mailbox_reference(board,target,by);
            const bool actual=board.attacked(target,by);
            ++checks;
            if(actual!=expected) {
                std::ostringstream out;
                out<<"attack mismatch in "<<label<<" at square "<<sq_name(target)
                   <<" by "<<(by==WHITE?"white":"black");
                reason=out.str(); return false;
            }
        }
        return true;
    };

    Board board;
    const char* fixtures[]={
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1",
        "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1",
        "8/2k5/3p4/4P3/3Q4/8/5K2/8 w - - 0 1",
        "4k3/8/8/8/8/8/8/4K3 w - - 0 1"
    };
    for(const char* fen:fixtures) {
        if(!board.set_fen(fen)) { reason="could not load attack-verification FEN"; return false; }
        if(!compare_position(board,"FEN fixture")) return false;
    }

    board.set_startpos();
    uint64_t seed=0xbb67ae8584caa73bULL;
    std::vector<Undo> history;
    for(int ply=0;ply<256;++ply) {
        if(!compare_position(board,"deterministic legal playout")) return false;
        auto moves=generate_legal(board,false);
        if(moves.empty()) break;
        seed^=seed<<13; seed^=seed>>7; seed^=seed<<17;
        history.push_back(board.do_move(moves[seed%moves.size()]));
    }
    while(!history.empty()) {
        board.undo_move(history.back()); history.pop_back();
        if(!compare_position(board,"deterministic undo")) return false;
    }
    std::ostringstream out;
    out<<checks<<" target/side attack queries matched the mailbox reference across FEN, playout and undo positions";
    reason=out.str(); return true;
}

std::vector<Move> generate_legal(Board& b, bool capturesOnly = false) {
    return generate_legal_filtered(b, capturesOnly ? MoveGenFilter::CAPTURES_ONLY : MoveGenFilter::ALL);
}

// Stage 46 regression: the fixed-output hot path must preserve exact move order.
bool verify_fixed_move_buffer(std::string& reason) {
    const char* fixtures[]={
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1",
        "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1",
        "4k3/P6p/8/8/8/8/8/4K3 w - - 0 1",
        "4k3/8/8/8/8/8/4r3/4K3 w - - 0 1"
    };
    constexpr MoveGenFilter filters[]={MoveGenFilter::ALL,MoveGenFilter::NOISY,
        MoveGenFilter::QUIET,MoveGenFilter::CAPTURES_ONLY};
    Board board; uint64_t comparisons=0;
    auto compare=[&](const char* label)->bool {
        for(MoveGenFilter filter:filters) {
            const auto reference=generate_legal_filtered(board,filter);
            FixedMoveBuffer fixed; generate_legal_filtered_into(board,filter,fixed);
            if(reference.size()!=fixed.size()) {
                std::ostringstream out; out<<"move count mismatch in "<<label; reason=out.str(); return false;
            }
            for(size_t i=0;i<reference.size();++i) {
                ++comparisons;
                if(reference[i].v!=fixed.begin()[i].v) {
                    std::ostringstream out; out<<"move/order mismatch in "<<label<<" at index "<<i;
                    reason=out.str(); return false;
                }
            }
        }
        return true;
    };
    for(const char* fen:fixtures) {
        if(!board.set_fen(fen)) {reason="invalid fixed-buffer verification FEN";return false;}
        if(!compare("FEN fixture")) return false;
    }
    board.set_startpos(); uint64_t seed=0x3c6ef372fe94f82bULL;
    for(int ply=0;ply<256;++ply) {
        if(!compare("deterministic legal playout")) return false;
        const auto legal=generate_legal(board); if(legal.empty()) break;
        seed^=seed<<13; seed^=seed>>7; seed^=seed<<17;
        (void)board.do_move(legal[seed%legal.size()]);
    }
    std::ostringstream out; out<<comparisons<<" ordered moves matched vector reference across all four filters";
    reason=out.str(); return true;
}

// Port of com.kelseyde.calvin.utils.notation.SAN.fromMove(). The move must
// be legal and not yet applied to the supplied board. Preserve Java's
// disambiguation behavior exactly, including its source-square comparison.
std::string move_to_san(Board& board, Move move) {
    const int movingPiece = board.sq[move.from()];
    if (!movingPiece) return "";
    const int movingType = type_of(movingPiece);
    const int capturedPiece = board.sq[move.to()];
    if (move.castle())
        return file_of(move.to()) > file_of(move.from()) ? "O-O" : "O-O-O";

    std::string notation;
    static constexpr char pieceCodes[] = "PNBRQK";
    if (movingType != PAWN) notation += pieceCodes[movingType];

    if (movingType != PAWN && movingType != KING) {
        const auto legalMoves = generate_legal(board);
        for (const Move candidate : legalMoves) {
            if (candidate.from() == move.from() || candidate.to() != move.to()) continue;
            if (board.sq[candidate.from()] != movingPiece) continue;
            const int fromFile = file_of(move.from());
            const int alternateFromFile = file_of(candidate.to()); // Java source behavior
            const int fromRank = rank_of(move.from());
            const int alternateFromRank = rank_of(candidate.from());
            if (fromFile != alternateFromFile) { notation += static_cast<char>('a' + fromFile); break; }
            if (fromRank != alternateFromRank) { notation += static_cast<char>('1' + fromRank); break; }
        }
    }

    if (capturedPiece || move.ep()) {
        if (movingType == PAWN) notation += static_cast<char>('a' + file_of(move.from()));
        notation += 'x';
    }
    notation += sq_name(move.to());
    if (move.promotion()) {
        notation += '=';
        notation += pieceCodes[move.promo_type()];
    }

    const Undo undo = board.do_move(move);
    if (board.in_check()) {
        const auto replies = generate_legal(board);
        notation += replies.empty() ? '#' : '+';
    }
    board.undo_move(undo);
    return notation;
}

// Native implementation of the intended Java PGN.toPGN(Board) format. The
// Java helper currently reverses Board.getMoves() (which is chronological and
// includes unused null capacity), so its public implementation cannot export
// normal games reliably. This uses the actual played-ply count and replays the
// line from the recorded initial FEN to produce SAN in chronological order.
std::string board_to_pgn(const Board& current) {
    Board replay;
    if (!replay.set_fen(current.history_start_fen.empty()
            ? "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"
            : current.history_start_fen))
        throw std::runtime_error("cannot reconstruct PGN starting position");

    std::ostringstream pgn;
    pgn << "[Event \"?\"]\n"
        << "[Site \"?\"]\n"
        << "[Date \"????.??.??\"]\n"
        << "[Round \"?\"]\n"
        << "[White \"?\"]\n"
        << "[Black \"?\"]\n"
        << "[Result \"*\"]\n";

    constexpr const char* START_FEN = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
    const bool standardStart = current.history_start_fen == START_FEN;
    if (!standardStart)
        pgn << "[SetUp \"1\"]\n[FEN \"" << current.history_start_fen << "\"]\n";

    for (size_t ply = 0; ply < current.move_history.size(); ++ply) {
        const Move move = current.move_history[ply];
        const auto legal = generate_legal(replay);
        if (std::find(legal.begin(), legal.end(), move) == legal.end())
            throw std::runtime_error("recorded game history is not legal from its starting FEN at ply "
                                     + std::to_string(ply + 1));

        if (replay.white_to_move) pgn << replay.fullmove << ". ";
        else if (ply == 0) pgn << replay.fullmove << "... ";
        pgn << move_to_san(replay, move) << " ";
        replay.do_move(move);
    }
    return pgn.str();
}

bool piece_attacks_square(const Board& b, int from, int target) {
    int pc = b.sq[from];
    if (!pc || from == target) return false;
    int type = type_of(pc), side = colour_of(pc);
    int df = file_of(target) - file_of(from);
    int dr = rank_of(target) - rank_of(from);
    int adf = std::abs(df), adr = std::abs(dr);
    if (type == PAWN) return adf == 1 && dr == (side == WHITE ? 1 : -1);
    if (type == KNIGHT) return (adf == 1 && adr == 2) || (adf == 2 && adr == 1);
    if (type == KING) return std::max(adf, adr) == 1;
    bool diagonal = adf == adr && adf > 0;
    bool straight = ((df == 0) != (dr == 0));
    if (type == BISHOP && !diagonal) return false;
    if (type == ROOK && !straight) return false;
    if (type == QUEEN && !diagonal && !straight) return false;
    if (type != BISHOP && type != ROOK && type != QUEEN) return false;
    int sf = (df > 0) - (df < 0), sr = (dr > 0) - (dr < 0);
    int f = file_of(from) + sf, r = rank_of(from) + sr;
    while (f != file_of(target) || r != rank_of(target)) {
        if (b.sq[square(f, r)]) return false;
        f += sf; r += sr;
    }
    return true;
}

int least_attacker_square(const Board& b, int target, int side) {
    for (int type = PAWN; type <= KING; ++type)
        for (int sq = 0; sq < 64; ++sq)
            if (b.sq[sq] && colour_of(b.sq[sq]) == side && type_of(b.sq[sq]) == type
                    && piece_attacks_square(b, sq, target))
                return sq;
    return NO_SQ;
}

int exchange_gain(Board& b, int target, int side, int occupantType, int depth) {
    if (depth >= 30) return 0;
    int from = least_attacker_square(b, target, side);
    if (from == NO_SQ) return 0;
    int attacker = b.sq[from];
    int attackerType = type_of(attacker);
    int oldTarget = b.sq[target];
    b.set_piece(from, 0);
    b.set_piece(target, attacker);
    // A king cannot be used as an attacker if the target remains defended.
    if (attackerType == KING && b.attacked(target, 1 - side)) {
        b.set_piece(from, attacker);
        b.set_piece(target, oldTarget);
        return 0;
    }
    int reply = exchange_gain(b, target, 1 - side, attackerType, depth + 1);
    b.set_piece(from, attacker);
    b.set_piece(target, oldTarget);
    return std::max(0, see_value(occupantType) - reply);
}

bool see_ge(const Board& board, Move move, int threshold) {
    if (!move) return false;
    int side = board.white_to_move ? WHITE : BLACK;
    int moving = board.sq[move.from()];
    if (!moving) return false;
    int capturedSquare = move.ep() ? move.to() + (side == WHITE ? -8 : 8) : move.to();
    int captured = board.sq[capturedSquare];
    int immediate = captured ? see_value(type_of(captured)) : 0;
    int occupantType = type_of(moving);
    if (move.promotion()) {
        immediate += see_value(move.promo_type()) - see_value(PAWN);
        occupantType = move.promo_type();
    }
    Board after = board;
    after.set_piece(move.from(), 0);
    if (move.ep()) after.set_piece(capturedSquare, 0);
    after.set_piece(move.to(), make_piece(occupantType, side));
    int reply = exchange_gain(after, move.to(), 1 - side, occupantType, 0);
    return immediate - reply >= threshold;
}

uint64_t perft(Board& b, int depth) {
    if(depth<=0)return 1;
    auto moves=generate_legal(b);
    if(depth==1)return moves.size();
    uint64_t n=0;
    for(Move m:moves){Undo u=b.do_move(m);n+=perft(b,depth-1);b.undo_move(u);} return n;
}

// C++17 allocator for NNUE parameter arrays. The serialized network format
// remains unchanged; alignment applies only to the in-memory copy.
template<typename T, std::size_t Alignment>
struct AlignedAllocator {
    using value_type = T;
    using size_type = std::size_t;
    using difference_type = std::ptrdiff_t;
    template<typename U> struct rebind { using other = AlignedAllocator<U, Alignment>; };

    AlignedAllocator() noexcept = default;
    template<typename U> AlignedAllocator(const AlignedAllocator<U, Alignment>&) noexcept {}
    T* allocate(std::size_t n) {
        if (n > std::numeric_limits<std::size_t>::max() / sizeof(T)) throw std::bad_array_new_length();
        return static_cast<T*>(::operator new(n * sizeof(T), std::align_val_t(Alignment)));
    }
    void deallocate(T* p, std::size_t) noexcept {
        ::operator delete(p, std::align_val_t(Alignment));
    }
};
template<typename T, typename U, std::size_t A>
constexpr bool operator==(const AlignedAllocator<T,A>&, const AlignedAllocator<U,A>&) noexcept { return true; }
template<typename T, typename U, std::size_t A>
constexpr bool operator!=(const AlignedAllocator<T,A>&, const AlignedAllocator<U,A>&) noexcept { return false; }

// --- Calvin NNUE: 16 input buckets, 768 features, 1024 hidden units, SCReLU ---
struct Network {
    std::vector<int16_t, AlignedAllocator<int16_t,64>> inputWeights;
    alignas(64) std::array<int16_t,HIDDEN> inputBias{};
    alignas(64) std::array<int16_t,HIDDEN*2> outputWeights{};
    int16_t outputBias=0;
    bool loaded=false;

    bool load() {
        const size_t weightCount=static_cast<size_t>(BUCKETS)*INPUTS*HIDDEN;
        const size_t required=(weightCount+HIDDEN+2*HIDDEN+1)*sizeof(int16_t);
        const size_t padded=(required+63u)&~static_cast<size_t>(63u);
        inputWeights.resize(weightCount);
#ifdef CALVIN_EMBEDDED_NET
        const unsigned char* data=calvin_net_begin;
        const size_t size=static_cast<size_t>(calvin_net_end-calvin_net_begin);
        if(!data||(size!=required&&size!=padded))return false;
        size_t off=0;
        auto read16=[&](){
            uint16_t u=static_cast<uint16_t>(data[off]) |
                       static_cast<uint16_t>(static_cast<uint16_t>(data[off+1])<<8);
            off+=2;
            return static_cast<int16_t>(u);
        };
        for(auto& x:inputWeights)x=read16();
        for(auto& x:inputBias)x=read16();
        for(auto& x:outputWeights)x=read16();
        outputBias=read16();
#else
        std::ifstream f("calvin1024_16b_hobbes_data.nnue",std::ios::binary);
        if(!f)f.open("./calvin/calvin1024_16b_hobbes_data.nnue",std::ios::binary);
        if(!f)return false;
        f.seekg(0,std::ios::end);
        const std::streamoff fileSize=f.tellg();
        if(fileSize<0||(static_cast<uintmax_t>(fileSize)!=required&&static_cast<uintmax_t>(fileSize)!=padded))return false;
        f.seekg(0,std::ios::beg);
        // Read straight into the final aligned parameter arrays. This avoids
        // the previous 12 MB temporary byte vector and the second full copy.
        auto readBlock=[&](int16_t* dst,size_t count){
            const size_t bytes=count*sizeof(int16_t);
            if(bytes>static_cast<size_t>(std::numeric_limits<std::streamsize>::max()))return false;
            f.read(reinterpret_cast<char*>(dst),static_cast<std::streamsize>(bytes));
            return f.good();
        };
        if(!readBlock(inputWeights.data(),inputWeights.size()) ||
           !readBlock(inputBias.data(),inputBias.size()) ||
           !readBlock(outputWeights.data(),outputWeights.size()) ||
           !readBlock(&outputBias,1))return false;
#if defined(__BYTE_ORDER__) && (__BYTE_ORDER__ == __ORDER_BIG_ENDIAN__)
        // The serialized network is little-endian; normalize only on a
        // big-endian host. Android ARM64 and supported desktop targets are LE.
        auto swap16=[](int16_t& x){
            uint16_t u=static_cast<uint16_t>(x);
            x=static_cast<int16_t>((u>>8)|(u<<8));
        };
        for(auto& x:inputWeights)swap16(x);
        for(auto& x:inputBias)swap16(x);
        for(auto& x:outputWeights)swap16(x);
        swap16(outputBias);
#endif
#endif
        loaded=true;
        return true;
    }
    const int16_t* bucket_weights(int bucket) const { return inputWeights.data()+static_cast<size_t>(bucket)*INPUTS*HIDDEN; }
};
Network NET;

// Exact 64-square bucket map from the updated Java NNUE configuration.
// The black perspective is rank-flipped before this lookup, just as in Java.
static constexpr int KING_BUCKET[64]={
     0, 1, 2, 3, 3, 2, 1, 0,
     4, 5, 6, 7, 7, 6, 5, 4,
     8, 8, 9, 9, 9, 9, 8, 8,
    10,10,11,11,11,11,10,10,
    12,12,13,13,13,13,12,12,
    12,12,13,13,13,13,12,12,
    14,14,15,15,15,15,14,14,
    14,14,15,15,15,15,14,14
};

static inline bool nnue_king_mirror(int kingSquare) { return file_of(kingSquare)>3; }
static inline int nnue_king_bucket(int kingSquare,int perspective) {
    const int oriented=perspective==WHITE?kingSquare:flip_rank(kingSquare);
    return KING_BUCKET[oriented];
}
static inline bool nnue_king_refresh_required(int oldKing,int newKing,int perspective) {
    return nnue_king_mirror(oldKing)!=nnue_king_mirror(newKing) ||
           nnue_king_bucket(oldKing,perspective)!=nnue_king_bucket(newKing,perspective);
}

// Keep each perspective accumulator on cache-line boundaries. HIDDEN is a
// multiple of 32, so each int16_t perspective occupies a whole number of
// 64-byte lines and the black perspective starts aligned as well.
struct alignas(64) Accumulator {
    alignas(64) std::array<int16_t,HIDDEN> white{};
    alignas(64) std::array<int16_t,HIDDEN> black{};
};
static_assert(alignof(Accumulator)==64, "NNUE accumulator must be cache-line aligned");
static_assert((HIDDEN*sizeof(int16_t))%64==0, "NNUE perspective must end on a cache-line boundary");

int feature_index(int piece, int sq, int pieceColour, int perspective, bool mirror) {
    int oriented=(perspective==WHITE?sq:flip_rank(sq)); if(mirror)oriented=flip_file(oriented);
    int colourOffset=(pieceColour==perspective?0:384);
    return colourOffset+piece*64+oriented;
}

struct NnueFeatureChange { int piece, square, colour, sign; };
struct NnueAccumulatorDelta { int index, sign; };

void apply_feature(std::array<int16_t,HIDDEN>& acc, const int16_t* weights, int idx, int sign) {
    const int16_t* w=weights+static_cast<size_t>(idx)*HIDDEN;
#if CALVIN_NEON
    for(int i=0;i<HIDDEN;i+=8){int16x8_t a=vld1q_s16(acc.data()+i),b=vld1q_s16(w+i);a=sign>0?vaddq_s16(a,b):vsubq_s16(a,b);vst1q_s16(acc.data()+i,a);}
#else
    for(int i=0;i<HIDDEN;++i) acc[i]=static_cast<int16_t>(static_cast<uint16_t>(acc[i])+static_cast<uint16_t>(sign*w[i]));
#endif
}

// Apply a whole Finny-cache board difference in one accumulator traversal.
// The old path loaded/stored the accumulator once per changed piece. This
// batches those updates while retaining the exact modulo-2^16 operation order.
static bool apply_feature_batch(std::array<int16_t,HIDDEN>& acc,
                                const int16_t* weights,
                                const NnueAccumulatorDelta* deltas, int count) {
    if(count<0 || count>128) return false;
    if(count==0) return true;
#if CALVIN_NEON
    // Resolve each feature row once, before traversing the hidden dimension.
    // The previous lane loop repeated the feature-index multiply/add and
    // sign branch for every eight-lane block. Separate compact pointer lists
    // leave only contiguous vector loads and additions in the hot loop.
    std::array<const int16_t*,128> addRows{};
    std::array<const int16_t*,128> subRows{};
    int addCount=0, subCount=0;
    for(int d=0;d<count;++d) {
        const int16_t* row=weights+static_cast<size_t>(deltas[d].index)*HIDDEN;
        if(deltas[d].sign>0) addRows[static_cast<size_t>(addCount++)]=row;
        else subRows[static_cast<size_t>(subCount++)]=row;
    }
    // Finny differences are discovered in piece/colour/bit-square order,
    // which is not necessarily the NNUE feature-row address order. Sort only
    // lists large enough to justify the setup cost; short lists retain their
    // discovery order. The threshold is compile-time configurable for target
    // ARM64 benchmarking. Sorting does not change results because signed-16
    // additions/subtractions are associative modulo 2^16.
    auto sort_feature_rows=[](std::array<const int16_t*,128>& rows,int rowCount) {
        // Finny discovery order can already match feature-row address order.
        // Avoid both insertion-sort shifts and general-purpose sorting in that
        // common case. All pointers refer into the same NNUE weight allocation.
        if(std::is_sorted(rows.begin(),rows.begin()+rowCount)) return;
        // Insertion sort has a small, predictable setup cost for short lists;
        // retain the standard-library introsort for larger lists.
        if(rowCount<=16) {
            for(int i=1;i<rowCount;++i) {
                const int16_t* row=rows[static_cast<size_t>(i)];
                int j=i;
                while(j>0 && row<rows[static_cast<size_t>(j-1)]) {
                    rows[static_cast<size_t>(j)]=rows[static_cast<size_t>(j-1)];
                    --j;
                }
                rows[static_cast<size_t>(j)]=row;
            }
        } else {
            std::sort(rows.begin(),rows.begin()+rowCount);
        }
    };
    if(addCount>=CALVIN_NNUE_ROW_SORT_THRESHOLD)
        sort_feature_rows(addRows,addCount);
    if(subCount>=CALVIN_NNUE_ROW_SORT_THRESHOLD)
        sort_feature_rows(subRows,subCount);
    // Positive and negative feature sums are independent. Signed-16 vector
    // arithmetic is modulo 2^16, so this regrouping remains bit-exact with
    // Java's sequential ShortVector add/sub operations.
    static_assert(HIDDEN%32==0, "batched NNUE kernel requires four-vector hidden tiles");
    // Process four adjacent eight-lane vectors per iteration. Each vector
    // has independent positive/negative reduction chains, exposing more
    // independent loads and arithmetic to the out-of-order core while the
    // feature rows stream through memory. The four accumulators are combined
    // independently, preserving the exact modulo-2^16 result in every lane.
    for(int i=0;i<HIDDEN;i+=32) {
        int16x8_t additions0=vdupq_n_s16(0);
        int16x8_t additions1=vdupq_n_s16(0);
        int16x8_t additions2=vdupq_n_s16(0);
        int16x8_t additions3=vdupq_n_s16(0);
        int16x8_t subtractions0=vdupq_n_s16(0);
        int16x8_t subtractions1=vdupq_n_s16(0);
        int16x8_t subtractions2=vdupq_n_s16(0);
        int16x8_t subtractions3=vdupq_n_s16(0);
        for(int d=0;d<addCount;++d) {
            const int16_t* base=addRows[static_cast<size_t>(d)];
            // Prefetch distance is a compile-time experiment, not an
            // unconditional optimization: 32 requests the next 32-lane tile,
            // 64 requests the tile after that, and 0 emits no hint. Guard the
            // address so every enabled hint remains inside this feature row.
#if CALVIN_NNUE_PREFETCH_DISTANCE > 0
            if(i+CALVIN_NNUE_PREFETCH_DISTANCE<HIDDEN)
                __builtin_prefetch(base+i+CALVIN_NNUE_PREFETCH_DISTANCE,0,1);
#endif
            const int16_t* row=base+i;
            additions0=vaddq_s16(additions0,vld1q_s16(row));
            additions1=vaddq_s16(additions1,vld1q_s16(row+8));
            additions2=vaddq_s16(additions2,vld1q_s16(row+16));
            additions3=vaddq_s16(additions3,vld1q_s16(row+24));
        }
        for(int d=0;d<subCount;++d) {
            const int16_t* base=subRows[static_cast<size_t>(d)];
#if CALVIN_NNUE_PREFETCH_DISTANCE > 0
            if(i+CALVIN_NNUE_PREFETCH_DISTANCE<HIDDEN)
                __builtin_prefetch(base+i+CALVIN_NNUE_PREFETCH_DISTANCE,0,1);
#endif
            const int16_t* row=base+i;
            subtractions0=vaddq_s16(subtractions0,vld1q_s16(row));
            subtractions1=vaddq_s16(subtractions1,vld1q_s16(row+8));
            subtractions2=vaddq_s16(subtractions2,vld1q_s16(row+16));
            subtractions3=vaddq_s16(subtractions3,vld1q_s16(row+24));
        }
        const int16x8_t delta0=vsubq_s16(additions0,subtractions0);
        const int16x8_t delta1=vsubq_s16(additions1,subtractions1);
        const int16x8_t delta2=vsubq_s16(additions2,subtractions2);
        const int16x8_t delta3=vsubq_s16(additions3,subtractions3);
        const int16x8_t value0=vaddq_s16(vld1q_s16(acc.data()+i),delta0);
        const int16x8_t value1=vaddq_s16(vld1q_s16(acc.data()+i+8),delta1);
        const int16x8_t value2=vaddq_s16(vld1q_s16(acc.data()+i+16),delta2);
        const int16x8_t value3=vaddq_s16(vld1q_s16(acc.data()+i+24),delta3);
        vst1q_s16(acc.data()+i,value0);
        vst1q_s16(acc.data()+i+8,value1);
        vst1q_s16(acc.data()+i+16,value2);
        vst1q_s16(acc.data()+i+24,value3);
    }
#else
    for(int i=0;i<HIDDEN;++i) {
        uint16_t value=static_cast<uint16_t>(acc[i]);
        for(int d=0;d<count;++d) {
            const uint16_t feature=static_cast<uint16_t>(weights[static_cast<size_t>(deltas[d].index)*HIDDEN+i]);
            value=deltas[d].sign>0?static_cast<uint16_t>(value+feature):static_cast<uint16_t>(value-feature);
        }
        std::memcpy(&acc[i],&value,sizeof(value));
    }
#endif
    return true;
}

// Java Accumulator.apply() fuses the move's feature deltas into one vector pass.
// The four legal update shapes are ADD, ADD_SUB, ADD_SUB_SUB and
// ADD_ADD_SUB_SUB. Every operation is signed-16 modular arithmetic, exactly
// like ShortVector.add/sub; the order is retained to match Java's expression.
static bool apply_fused_features(std::array<int16_t,HIDDEN>& acc,
                                 const int16_t* weights, int perspective,
                                 bool mirror, const NnueFeatureChange* changes,
                                 int count) {
    int adds[2]{}, subs[2]{}, addCount=0, subCount=0;
    for(int i=0;i<count;++i) {
        const int idx=feature_index(changes[i].piece,changes[i].square,
                                    changes[i].colour,perspective,mirror);
        if(changes[i].sign>0) { if(addCount>=2) return false; adds[addCount++]=idx; }
        else { if(subCount>=2) return false; subs[subCount++]=idx; }
    }
    if(!((addCount==1&&subCount==0)||(addCount==1&&subCount==1)||
         (addCount==1&&subCount==2)||(addCount==2&&subCount==2))) return false;
    const int16_t* a1=addCount>0?weights+static_cast<size_t>(adds[0])*HIDDEN:nullptr;
    const int16_t* a2=addCount>1?weights+static_cast<size_t>(adds[1])*HIDDEN:nullptr;
    const int16_t* s1=subCount>0?weights+static_cast<size_t>(subs[0])*HIDDEN:nullptr;
    const int16_t* s2=subCount>1?weights+static_cast<size_t>(subs[1])*HIDDEN:nullptr;
#if CALVIN_NEON
    // Select the update shape once, outside the lane loop. Combine independent
    // feature deltas before applying them to the accumulator so the hot loop
    // has no per-vector pointer tests and a shorter accumulator dependency
    // chain. All operations remain modulo 2^16, matching Java short vectors.
    if(addCount==1 && subCount==0) {
        for(int i=0;i<HIDDEN;i+=8) {
            const int16x8_t delta=vld1q_s16(a1+i);
            const int16x8_t value=vaddq_s16(vld1q_s16(acc.data()+i),delta);
            vst1q_s16(acc.data()+i,value);
        }
    } else if(addCount==1 && subCount==1) {
        for(int i=0;i<HIDDEN;i+=8) {
            const int16x8_t delta=vsubq_s16(vld1q_s16(a1+i),vld1q_s16(s1+i));
            const int16x8_t value=vaddq_s16(vld1q_s16(acc.data()+i),delta);
            vst1q_s16(acc.data()+i,value);
        }
    } else if(addCount==1 && subCount==2) {
        for(int i=0;i<HIDDEN;i+=8) {
            const int16x8_t subtract=vaddq_s16(vld1q_s16(s1+i),vld1q_s16(s2+i));
            const int16x8_t delta=vsubq_s16(vld1q_s16(a1+i),subtract);
            const int16x8_t value=vaddq_s16(vld1q_s16(acc.data()+i),delta);
            vst1q_s16(acc.data()+i,value);
        }
    } else { // ADD_ADD_SUB_SUB
        for(int i=0;i<HIDDEN;i+=8) {
            const int16x8_t add=vaddq_s16(vld1q_s16(a1+i),vld1q_s16(a2+i));
            const int16x8_t subtract=vaddq_s16(vld1q_s16(s1+i),vld1q_s16(s2+i));
            const int16x8_t delta=vsubq_s16(add,subtract);
            const int16x8_t value=vaddq_s16(vld1q_s16(acc.data()+i),delta);
            vst1q_s16(acc.data()+i,value);
        }
    }
#else
    for(int i=0;i<HIDDEN;++i) {
        uint16_t v=static_cast<uint16_t>(acc[i]);
        if(a1) v=static_cast<uint16_t>(v+static_cast<uint16_t>(a1[i]));
        if(a2) v=static_cast<uint16_t>(v+static_cast<uint16_t>(a2[i]));
        if(s1) v=static_cast<uint16_t>(v-static_cast<uint16_t>(s1[i]));
        if(s2) v=static_cast<uint16_t>(v-static_cast<uint16_t>(s2[i]));
        std::memcpy(&acc[i],&v,sizeof(v));
    }
#endif
    return true;
}

// Java InputBucketCache (Finny tables): one cached accumulator and board
// signature for each perspective, mirror orientation, and king bucket. A
// thread-local instance mirrors Java's per-NNUE/per-search-worker ownership and
// avoids races between Lazy-SMP workers.
struct alignas(64) InputBucketCacheEntry {
    std::array<uint64_t,8> bitboards{}; // six piece types, white occupancy, black occupancy
    // The preceding 64-byte signature leaves this vector cache-line aligned.
    alignas(64) std::array<int16_t,HIDDEN> features{};
    bool valid=false;
};
using InputBucketCache = std::array<std::array<std::array<InputBucketCacheEntry,BUCKETS>,2>,2>;
static thread_local InputBucketCache INPUT_BUCKET_CACHE{};

static std::array<uint64_t,8> nnue_board_bitboards(const Board& b) {
    // Board already maintains these sets incrementally. Reuse them directly
    // instead of rescanning the 64-square mailbox on every Finny-cache refresh.
    std::array<uint64_t,8> bb{};
    bb[6]=b.colour_bb[WHITE];
    bb[7]=b.colour_bb[BLACK];
    for(int type=0;type<6;++type)
        bb[static_cast<size_t>(type)]=b.piece_bb[WHITE][static_cast<size_t>(type)] |
                                     b.piece_bb[BLACK][static_cast<size_t>(type)];
    return bb;
}

static std::array<uint64_t,8> nnue_board_bitboards_mailbox_reference(const Board& b) {
    std::array<uint64_t,8> bb{};
    for(int sq=0;sq<64;++sq) {
        const int pc=b.sq[sq]; if(!pc) continue;
        const int type=type_of(pc), colour=colour_of(pc);
        const uint64_t bit=1ULL<<sq;
        if(type>=0&&type<6) bb[static_cast<size_t>(type)]|=bit;
        bb[static_cast<size_t>(6+colour)]|=bit;
    }
    return bb;
}

static void rebuild_perspective_uncached(const Board& b, int perspective, std::array<int16_t,HIDDEN>& acc) {
    const int king=b.king_square(perspective); if(king==NO_SQ){acc.fill(0);return;}
    const bool mirror=nnue_king_mirror(king); const int bucket=nnue_king_bucket(king,perspective);
    std::copy(NET.inputBias.begin(),NET.inputBias.end(),acc.begin());
    const int16_t* weights=NET.bucket_weights(bucket);
    for(int sq=0;sq<64;++sq) { const int pc=b.sq[sq]; if(!pc) continue;
        apply_feature(acc,weights,feature_index(type_of(pc),sq,colour_of(pc),perspective,mirror),+1);
    }
}

void rebuild_perspective(const Board& b, int perspective, std::array<int16_t,HIDDEN>& acc) {
    const int king=b.king_square(perspective); if(king==NO_SQ){acc.fill(0);return;}
    const bool mirror=nnue_king_mirror(king); const int bucket=nnue_king_bucket(king,perspective);
    auto& entry=INPUT_BUCKET_CACHE[static_cast<size_t>(perspective)][mirror?0u:1u][static_cast<size_t>(bucket)];
    const auto current=nnue_board_bitboards(b);
    if(!entry.valid) {
        entry.features=NET.inputBias;
        entry.bitboards.fill(0);
        entry.valid=true;
    }
    const int16_t* weights=NET.bucket_weights(bucket);
    // Build a compact list of changed feature indices first, then traverse the
    // hidden accumulator only once. Capacity 128 safely covers the maximum
    // possible additions/removals between two legal chess positions.
    std::array<NnueAccumulatorDelta,128> deltas{};
    int deltaCount=0;
    for(int colour=0;colour<2;++colour) for(int type=0;type<6;++type) {
        const uint64_t now=current[static_cast<size_t>(type)] & current[static_cast<size_t>(6+colour)];
        const uint64_t was=entry.bitboards[static_cast<size_t>(type)] & entry.bitboards[static_cast<size_t>(6+colour)];
        uint64_t added=now&~was, removed=was&~now;
        while(added) { const int sq=__builtin_ctzll(added); added&=added-1;
            if(deltaCount>=static_cast<int>(deltas.size())) { entry.valid=false; return; }
            deltas[static_cast<size_t>(deltaCount++)]={feature_index(type,sq,colour,perspective,mirror),+1};
        }
        while(removed) { const int sq=__builtin_ctzll(removed); removed&=removed-1;
            if(deltaCount>=static_cast<int>(deltas.size())) { entry.valid=false; return; }
            deltas[static_cast<size_t>(deltaCount++)]={feature_index(type,sq,colour,perspective,mirror),-1};
        }
    }
    if(!apply_feature_batch(entry.features,weights,deltas.data(),deltaCount)) { entry.valid=false; return; }
    entry.bitboards=current;
    acc=entry.features;
}

void rebuild_accumulator(const Board& b, Accumulator& a) { rebuild_perspective(b,WHITE,a.white); rebuild_perspective(b,BLACK,a.black); }

void update_accumulator(const Board& after, const Undo& u, const Accumulator& prev, Accumulator& next) {
    if(u.null_move){next=prev;return;}
    next=prev; int us=after.white_to_move?BLACK:WHITE; Move m=u.move;
    NnueFeatureChange ch[6]; int n=0;
    ch[n++]={type_of(u.moving),m.from(),us,-1};
    ch[n++]={m.promotion()?m.promo_type():type_of(u.moving),m.castle()?u.castle_king_to:m.to(),us,+1};
    if(u.captured)ch[n++]={type_of(u.captured),u.captured_sq,1-us,-1};
    if(m.castle()) { ch[n++]={ROOK,u.castle_rook_from,us,-1};ch[n++]={ROOK,u.castle_rook_to,us,+1}; }
    for(int perspective=0;perspective<2;++perspective){
        int oldKing=(perspective==us&&type_of(u.moving)==KING)?m.from():after.king_square(perspective);
        int newKing=after.king_square(perspective);
        bool newMirror=nnue_king_mirror(newKing);
        int newBucket=nnue_king_bucket(newKing,perspective);
        auto& target=perspective==WHITE?next.white:next.black;
        if(nnue_king_refresh_required(oldKing,newKing,perspective)){rebuild_perspective(after,perspective,target);continue;}
        const int16_t* weights=NET.bucket_weights(newBucket);
        // Java's Accumulator.apply() performs one fused pass for each
        // perspective. A fallback is retained for defensive handling of any
        // future move shape outside Java's four declared update forms.
        if(!apply_fused_features(target,weights,perspective,newMirror,ch,n))
            for(int i=0;i<n;++i)apply_feature(target,weights,feature_index(ch[i].piece,ch[i].square,ch[i].colour,perspective,newMirror),ch[i].sign);
    }
}

static int16_t wrap_i16(int32_t value) {
    uint16_t bits=static_cast<uint16_t>(static_cast<uint32_t>(value));
    int16_t result; std::memcpy(&result,&bits,sizeof(result)); return result;
}

static int32_t wrap_i32(int64_t value) {
    uint32_t bits=static_cast<uint32_t>(static_cast<uint64_t>(value));
    int32_t result; std::memcpy(&result,&bits,sizeof(result)); return result;
}

int nnue_forward(const Accumulator& a, int stm) {
    const auto& us=stm==WHITE?a.white:a.black; const auto& them=stm==WHITE?a.black:a.white;
    int64_t sum=0;
#if CALVIN_NEON
    // Keep the Java ShortVector 16-bit wrapping multiply, then use widening
    // multiply-accumulate pairs.  This replaces separate sign-extension,
    // 32-bit multiply and 64-bit lane-extension sequences with NEON SMLALP
    // style operations while retaining the exact wrapped intermediate value.
    int64x2_t sumUs=vdupq_n_s64(0), sumThem=vdupq_n_s64(0);
    const int16x8_t zero=vdupq_n_s16(0), ceiling=vdupq_n_s16(255);
    for(int i=0;i<HIDDEN;i+=8){
        int16x8_t u=vminq_s16(vmaxq_s16(vld1q_s16(us.data()+i),zero),ceiling);
        int16x8_t t=vminq_s16(vmaxq_s16(vld1q_s16(them.data()+i),zero),ceiling);
        int16x8_t wu=vld1q_s16(NET.outputWeights.data()+i);
        int16x8_t wt=vld1q_s16(NET.outputWeights.data()+HIDDEN+i);
        // Java ShortVector.mul wraps to signed 16-bit before widening.
        int16x8_t ut=vmulq_s16(u,wu), tt=vmulq_s16(t,wt);
        sumUs=vpadalq_s32(sumUs,vmull_s16(vget_low_s16(u),vget_low_s16(ut)));
        sumUs=vpadalq_s32(sumUs,vmull_s16(vget_high_s16(u),vget_high_s16(ut)));
        sumThem=vpadalq_s32(sumThem,vmull_s16(vget_low_s16(t),vget_low_s16(tt)));
        sumThem=vpadalq_s32(sumThem,vmull_s16(vget_high_s16(t),vget_high_s16(tt)));
    }
    sum=vgetq_lane_s64(sumUs,0)+vgetq_lane_s64(sumUs,1)+
        vgetq_lane_s64(sumThem,0)+vgetq_lane_s64(sumThem,1);
#else
    for(int i=0;i<HIDDEN;++i){
        int u=std::clamp<int>(us[i],0,255),t=std::clamp<int>(them[i],0,255);
        int16_t ut=wrap_i16(u*static_cast<int>(NET.outputWeights[i]));
        int16_t tt=wrap_i16(t*static_cast<int>(NET.outputWeights[HIDDEN+i]));
        sum+=static_cast<int64_t>(u)*ut+static_cast<int64_t>(t)*tt;
    }
#endif
    // Screlu uses IntVector accumulators and Java int arithmetic. Preserve the
    // 32-bit wrap at the reduction boundary and at each subsequent operation.
    int32_t eval=wrap_i32(sum);
    eval=eval/255;
    eval=wrap_i32(static_cast<int64_t>(eval)+NET.outputBias);
    eval=wrap_i32(static_cast<int64_t>(eval)*153);
    eval=eval/(255*64);
    return eval;
}

static int nnue_forward_scalar_reference(const Accumulator& a, int stm) {
    const auto& us=stm==WHITE?a.white:a.black;
    const auto& them=stm==WHITE?a.black:a.white;
    int64_t sum=0;
    for(int i=0;i<HIDDEN;++i) {
        const int u=std::clamp<int>(us[static_cast<size_t>(i)],0,255);
        const int t=std::clamp<int>(them[static_cast<size_t>(i)],0,255);
        const int16_t up=wrap_i16(u*static_cast<int>(NET.outputWeights[static_cast<size_t>(i)]));
        const int16_t tp=wrap_i16(t*static_cast<int>(NET.outputWeights[static_cast<size_t>(HIDDEN+i)]));
        sum+=static_cast<int64_t>(u)*up+static_cast<int64_t>(t)*tp;
    }
    int32_t eval=wrap_i32(sum);
    eval=eval/255;
    eval=wrap_i32(static_cast<int64_t>(eval)+NET.outputBias);
    eval=wrap_i32(static_cast<int64_t>(eval)*153);
    return eval/(255*64);
}

bool verify_nnue_forward_kernel(std::string& reason) {
    if(!NET.loaded) { reason="NNUE network is not loaded"; return false; }
    uint32_t state=0x91e10da5u;
    auto next=[&]() { state^=state<<13; state^=state>>17; state^=state<<5; return state; };
    // Use deterministic full-range synthetic output parameters so this test
    // exercises signed wrapping even when CI uses a placeholder network.
    const auto savedWeights=NET.outputWeights;
    const int16_t savedBias=NET.outputBias;
    for(auto& weight:NET.outputWeights) weight=static_cast<int16_t>(next()&0xffffu);
    NET.outputBias=static_cast<int16_t>(next()&0xffffu);
    Accumulator a;
    for(int sample=0;sample<256;++sample) {
        for(int i=0;i<HIDDEN;++i) {
            a.white[static_cast<size_t>(i)]=static_cast<int16_t>(next()&0xffffu);
            a.black[static_cast<size_t>(i)]=static_cast<int16_t>(next()&0xffffu);
        }
        for(int stm=0;stm<2;++stm) {
            const int fast=nnue_forward(a,stm);
            const int reference=nnue_forward_scalar_reference(a,stm);
            if(fast!=reference) {
                NET.outputWeights=savedWeights; NET.outputBias=savedBias;
                reason="SIMD/scalar NNUE forward mismatch at sample "+std::to_string(sample)+", side "+std::to_string(stm)+": "+std::to_string(fast)+" != "+std::to_string(reference);
                return false;
            }
        }
    }
    NET.outputWeights=savedWeights; NET.outputBias=savedBias;
    reason="512 deterministic SIMD/scalar forward comparisons with full-range synthetic output weights; exact Java 16-bit wrap and 32-bit reduction semantics preserved";
    return true;
}

bool same_accumulator(const Accumulator& a,const Accumulator& b) {
    return a.white==b.white && a.black==b.black;
}

bool verify_fused_accumulator_updates(std::string& reason) {
    // Deterministic, non-zero synthetic feature weights let this arithmetic
    // test run without the production NNUE file. Compare the fused production
    // kernel with Java's sequential ShortVector add/sub expression lane by lane.
    std::vector<int16_t> weights(static_cast<size_t>(INPUTS)*HIDDEN);
    uint32_t state=0x6d2b79f5u;
    auto next=[&]() { state^=state<<13; state^=state>>17; state^=state<<5; return state; };
    for(auto& v:weights) v=static_cast<int16_t>(next()&0xffffu);
    const int shapes[4][4]={{1,0,0,0},{1,1,0,0},{1,2,0,0},{2,2,0,0}};
    int comparisons=0;
    uint64_t directJavaHash=0xcbf29ce484222325ULL;
    for(int perspective=0;perspective<2;++perspective) for(int mirror=0;mirror<2;++mirror)
      for(const auto& shape:shapes) for(int trial=0;trial<12;++trial) {
        std::array<int16_t,HIDDEN> fused{},reference{};
        for(int i=0;i<HIDDEN;++i) fused[i]=reference[i]=static_cast<int16_t>(next()&0xffffu);
        NnueFeatureChange changes[4]; int count=0;
        for(int i=0;i<shape[0];++i) changes[count++]={i%6,static_cast<int>(next()%64),static_cast<int>(next()%2),+1};
        for(int i=0;i<shape[1];++i) changes[count++]={static_cast<int>(next()%6),static_cast<int>(next()%64),static_cast<int>(next()%2),-1};
        if(!apply_fused_features(fused,weights.data(),perspective,mirror,changes,count)) {
          reason="fused kernel rejected a Java update shape"; return false;
        }
        for(int i=0;i<count;++i) apply_feature(reference,weights.data(),feature_index(changes[i].piece,changes[i].square,changes[i].colour,perspective,mirror),changes[i].sign);
        if(fused!=reference) { reason="fused/sequential lane mismatch at perspective "+std::to_string(perspective)+", mirror "+std::to_string(mirror)+", trial "+std::to_string(trial); return false; }
        for(int16_t lane:fused) {
            uint16_t v=static_cast<uint16_t>(lane);
            directJavaHash^=static_cast<uint8_t>(v); directJavaHash*=0x100000001b3ULL;
            directJavaHash^=static_cast<uint8_t>(v>>8); directJavaHash*=0x100000001b3ULL;
        }
        ++comparisons;
      }
    std::ostringstream hashText; hashText<<std::hex<<std::setfill('0')<<std::setw(16)<<directJavaHash;
    reason=std::to_string(comparisons)+" fused-versus-sequential accumulator comparisons across all four Java update forms; JAVA_FUSED "+std::to_string(comparisons)+" "+hashText.str();
    return true;
}

bool verify_nnue_feature_batch(std::string& reason) {
    std::vector<int16_t> weights(static_cast<size_t>(INPUTS)*HIDDEN);
    for(size_t i=0;i<weights.size();++i) {
        uint32_t x=static_cast<uint32_t>(i)*747796405u+2891336453u;
        x=((x>>((x>>28)+4))^x)*277803737u;
        x=(x>>22)^x;
        weights[i]=static_cast<int16_t>(static_cast<uint16_t>(x));
    }
    uint32_t state=0x56a11u;
    size_t comparisons=0;
    for(int fixture=0;fixture<192;++fixture) {
        std::array<int16_t,HIDDEN> batched{}, sequential{};
        for(int i=0;i<HIDDEN;++i) {
            state=state*1664525u+1013904223u;
            batched[static_cast<size_t>(i)]=static_cast<int16_t>(static_cast<uint16_t>(state>>8));
        }
        sequential=batched;
        const int count=fixture%65;
        std::array<NnueAccumulatorDelta,128> deltas{};
        for(int d=0;d<count;++d) {
            state=state*1664525u+1013904223u;
            const int index=static_cast<int>(state%INPUTS);
            const int sign=(state&0x100u)?+1:-1;
            deltas[static_cast<size_t>(d)]={index,sign};
            apply_feature(sequential,weights.data(),index,sign);
        }
        if(!apply_feature_batch(batched,weights.data(),deltas.data(),count) || batched!=sequential) {
            reason="batched Finny feature update differs from sequential feature application at fixture "+std::to_string(fixture);
            return false;
        }
        ++comparisons;
    }
    reason=std::to_string(comparisons)+" deterministic full-range batched-versus-sequential NNUE accumulator comparisons passed (0-64 feature deltas per fixture)";
    return true;
}

bool verify_nnue_weight_layout(std::string& reason) {
    const auto aligned=[](const void* p) {
        return p && (reinterpret_cast<uintptr_t>(p)&static_cast<uintptr_t>(63))==0;
    };
    if (!NET.loaded || NET.inputWeights.empty()) {
        reason="NNUE network is not loaded";
        return false;
    }
    if (!aligned(NET.inputWeights.data()) || !aligned(NET.inputBias.data()) ||
        !aligned(NET.outputWeights.data())) {
        reason="one or more NNUE parameter arrays are not 64-byte aligned";
        return false;
    }
    constexpr size_t rowBytes=static_cast<size_t>(HIDDEN)*sizeof(int16_t);
    constexpr size_t bucketBytes=static_cast<size_t>(INPUTS)*rowBytes;
    static_assert(rowBytes%64==0, "each NNUE feature row must preserve 64-byte alignment");
    static_assert(bucketBytes%64==0, "each NNUE input bucket must preserve 64-byte alignment");
    size_t checkedRows=0;
    for (int bucket=0; bucket<BUCKETS; ++bucket) {
        const int16_t* bucketBase=NET.bucket_weights(bucket);
        if (!aligned(bucketBase)) {
            reason="NNUE input bucket "+std::to_string(bucket)+" is not 64-byte aligned";
            return false;
        }
        for (int feature=0; feature<INPUTS; ++feature) {
            const int16_t* row=bucketBase+static_cast<size_t>(feature)*HIDDEN;
            if (!aligned(row)) {
                reason="NNUE feature row is not 64-byte aligned at bucket "+
                       std::to_string(bucket)+", feature "+std::to_string(feature);
                return false;
            }
            ++checkedRows;
        }
    }
    reason=std::to_string(checkedRows)+
           " feature rows checked: every 2-KiB row and bucket starts on a 64-byte boundary; input bias and output weights are aligned; serialized network layout is unchanged";
    return true;
}

bool verify_nnue_accumulator_layout(std::string& reason) {
    Accumulator accumulator;
    InputBucketCacheEntry entry;
    const auto aligned=[](const void* p) {
        return (reinterpret_cast<uintptr_t>(p)&static_cast<uintptr_t>(63))==0;
    };
    if(!aligned(&accumulator) || !aligned(accumulator.white.data()) ||
       !aligned(accumulator.black.data())) {
        reason="one or more accumulator vectors are not 64-byte aligned";
        return false;
    }
    if(!aligned(&entry) || !aligned(entry.features.data())) {
        reason="Finny cache entry or feature vector is not 64-byte aligned";
        return false;
    }
    if(reinterpret_cast<const char*>(accumulator.black.data())-
       reinterpret_cast<const char*>(accumulator.white.data()) !=
       static_cast<ptrdiff_t>(HIDDEN*sizeof(int16_t))) {
        reason="perspective accumulators are not contiguous";
        return false;
    }
    reason="Accumulator and Finny feature vectors are 64-byte aligned; perspective vectors are contiguous";
    return true;
}

bool verify_input_bucket_cache(std::string& reason) {
    const std::array<std::string,6> fens={
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/1P1Pp2k/8/4K3/8/8 w - e6 0 1",
        "r3k2r/P6P/8/8/8/8/p6p/R3K2R w KQkq - 0 1",
        "4k3/8/8/8/8/8/8/3K3R w - - 0 1",
        "4k3/8/8/8/8/8/8/5KR1 w G - 0 1"
    };
    // Start with a cold cache, then revisit positions in a deliberately mixed
    // order so each perspective/mirror/bucket entry is reused and diffed.
    INPUT_BUCKET_CACHE=InputBucketCache{};
    size_t checks=0;
    for(int pass=0;pass<4;++pass) for(size_t j=0;j<fens.size();++j) {
        const size_t i=(pass%2==0)?j:(fens.size()-1-j);
        Board b; if(!b.set_fen(fens[i])) { reason="Finny-cache fixture parse failed"; return false; }
        if(nnue_board_bitboards(b)!=nnue_board_bitboards_mailbox_reference(b)) {
            reason="bitboard-backed NNUE board signature differs from mailbox reference at fixture "+std::to_string(i);
            INPUT_BUCKET_CACHE=InputBucketCache{}; return false;
        }
        Accumulator cached, fresh; rebuild_accumulator(b,cached);
        rebuild_perspective_uncached(b,WHITE,fresh.white);
        rebuild_perspective_uncached(b,BLACK,fresh.black);
        if(!same_accumulator(cached,fresh)) {
            reason="cached accumulator differs from uncached rebuild at pass "+std::to_string(pass)+", fixture "+std::to_string(i);
            INPUT_BUCKET_CACHE=InputBucketCache{}; return false;
        }
        ++checks;
    }
    INPUT_BUCKET_CACHE=InputBucketCache{};
    reason=std::to_string(checks)+" cached-vs-uncached refresh comparisons and bitboard/mailbox signature comparisons passed across mixed bucket/mirror reuse";
    return true;
}

bool verify_accumulator_updates(std::string& reason) {
    const std::array<std::string,7> fens={
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/1P1Pp2k/8/4K3/8/8 w - e6 0 1",
        "r3k2r/P6P/8/8/8/8/p6p/R3K2R w KQkq - 0 1",
        "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1",
        "4k3/8/8/8/8/8/8/3K3R w H - 0 1",
        "4k3/8/8/8/8/8/8/5KR1 w G - 0 1"
    };
    for(size_t p=0;p<fens.size();++p) {
        Board b; if(!b.set_fen(fens[p])) { reason="test FEN parse failed"; return false; }
        Accumulator parent; rebuild_accumulator(b,parent);
        auto moves=generate_legal(b);
        for(Move m:moves) {
            Undo u=b.do_move(m); Accumulator incremental; update_accumulator(b,u,parent,incremental);
            Accumulator rebuilt; rebuild_accumulator(b,rebuilt);
            if(!same_accumulator(incremental,rebuilt)) {
                reason="incremental mismatch in position "+std::to_string(p)+" after "+move_to_uci(m); return false;
            }
            b.undo_move(u);
        }
    }
    reason="all legal child positions match full NNUE accumulator refresh"; return true;
}

bool verify_accumulator_sequences(std::string& reason) {
    const std::array<std::string,7> fens={
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/1P1Pp2k/8/4K3/8/8 w - e6 0 1",
        "r3k2r/P6P/8/8/8/8/p6p/R3K2R w KQkq - 0 1",
        "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1",
        "4k3/8/8/8/8/8/8/3K3R w H - 0 1",
        "4k3/8/8/8/8/8/8/5KR1 w G - 0 1"
    };
    uint64_t rng=0x6a09e667f3bcc909ULL;
    auto next_random=[&](){rng^=rng<<13;rng^=rng>>7;rng^=rng<<17;return rng;};
    size_t totalPlies=0,totalUndos=0;
    const bool old960=UCI_CHESS960;
    for(size_t game=0;game<fens.size();++game) {
        UCI_CHESS960=(game>=5);
        Board board;
        if(!board.set_fen(fens[game])) { UCI_CHESS960=old960;reason="sequence fixture FEN parse failed at case "+std::to_string(game);return false; }
        const uint64_t rootKey=board.key;
        const auto rootSquares=board.sq;
        Accumulator root; rebuild_accumulator(board,root);
        std::vector<Accumulator> stack; stack.push_back(root);
        std::vector<Undo> undos;
        const int limit=(game==3?48:72);
        for(int ply=0;ply<limit;++ply) {
            auto legal=generate_legal(board);
            if(legal.empty()) break;
            Move move=legal[static_cast<size_t>(next_random()%legal.size())];
            Undo undo=board.do_move(move);
            Accumulator child; update_accumulator(board,undo,stack.back(),child);
            Accumulator rebuilt; rebuild_accumulator(board,rebuilt);
            if(!same_accumulator(child,rebuilt)) {
                UCI_CHESS960=old960;
                reason="multi-ply incremental mismatch game "+std::to_string(game)+" ply "+std::to_string(ply+1)+" move "+move_to_uci(move);
                return false;
            }
            if(nnue_forward(child,board.white_to_move?WHITE:BLACK)!=nnue_forward(rebuilt,board.white_to_move?WHITE:BLACK)) {
                UCI_CHESS960=old960;reason="incremental evaluation mismatch after "+move_to_uci(move);return false;
            }
            undos.push_back(undo); stack.push_back(child); ++totalPlies;
        }
        while(!undos.empty()) {
            board.undo_move(undos.back()); undos.pop_back(); stack.pop_back(); ++totalUndos;
            Accumulator rebuilt; rebuild_accumulator(board,rebuilt);
            if(!same_accumulator(stack.back(),rebuilt)) {
                UCI_CHESS960=old960;reason="accumulator stack restoration mismatch during reverse unwind in game "+std::to_string(game);return false;
            }
        }
        Accumulator finalRoot; rebuild_accumulator(board,finalRoot);
        if(board.key!=rootKey || board.sq!=rootSquares) {
            UCI_CHESS960=old960;reason="board state was not restored after complete make/unmake sequence";return false;
        }
        if(!same_accumulator(stack.back(),finalRoot)) {
            UCI_CHESS960=old960;reason="root accumulator not restored after complete unwind";return false;
        }
    }
    UCI_CHESS960=old960;
    reason=std::to_string(totalPlies)+" deterministic legal plies matched full refresh; "+std::to_string(totalUndos)+" reverse unmake steps restored accumulator stack across "+std::to_string(fens.size())+" fixtures";
    return true;
}


bool verify_move_generated_accumulator_updates(std::string& reason) {
    struct Case { const char* fen; const char* move; bool chess960; bool capture; bool ep; bool promotion; bool castle; };
    const Case cases[]={
        {"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1","e2e4",false,false,false,false,false},
        {"4k3/8/8/3p4/4P3/8/8/4K3 w - - 0 1","e4d5",false,true,false,false,false},
        {"4k3/8/8/3pP3/8/8/8/4K3 w - d6 0 1","e5d6",false,true,true,false,false},
        {"4k3/P7/8/8/8/8/8/4K3 w - - 0 1","a7a8q",false,false,false,true,false},
        {"r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1","e1g1",false,false,false,false,true},
        {"4k3/8/8/8/8/8/8/3K3R w H - 0 1","d1h1",true,true,false,false,true},
        {"4k3/8/8/8/8/8/8/5KR1 w G - 0 1","f1g1",true,true,false,false,true}
    };
    const bool oldMode=UCI_CHESS960;
    for(size_t i=0;i<std::size(cases);++i) {
        UCI_CHESS960=cases[i].chess960;
        Board b;
        if(!b.set_fen(cases[i].fen)) { UCI_CHESS960=oldMode; reason="fixture FEN parse failed at case "+std::to_string(i); return false; }
        const auto legal=generate_legal(b);
        auto it=std::find_if(legal.begin(),legal.end(),[&](Move m){return move_to_uci(m)==cases[i].move;});
        if(it==legal.end()) { UCI_CHESS960=oldMode; reason="expected legal move missing: "+std::string(cases[i].move); return false; }
        const Move m=*it;
        if(m.castle()!=cases[i].castle || m.ep()!=cases[i].ep || m.promotion()!=cases[i].promotion
                || ((b.sq[m.to()]!=0)||m.ep())!=cases[i].capture) {
            UCI_CHESS960=oldMode; reason="move classification mismatch for "+std::string(cases[i].move); return false;
        }
        Accumulator parent; rebuild_accumulator(b,parent);
        Undo u=b.do_move(m);
        Accumulator incremental; update_accumulator(b,u,parent,incremental);
        Accumulator rebuilt; rebuild_accumulator(b,rebuilt);
        if(!same_accumulator(incremental,rebuilt)) {
            UCI_CHESS960=oldMode; reason="incremental/full-refresh mismatch after "+std::string(cases[i].move); return false;
        }
        if(nnue_forward(incremental,b.white_to_move?WHITE:BLACK)!=nnue_forward(rebuilt,b.white_to_move?WHITE:BLACK)) {
            UCI_CHESS960=oldMode; reason="evaluation mismatch after "+std::string(cases[i].move); return false;
        }
        b.undo_move(u);
        Accumulator restored; rebuild_accumulator(b,restored);
        if(!same_accumulator(parent,restored)) {
            UCI_CHESS960=oldMode; reason="parent accumulator not restored after "+std::string(cases[i].move); return false;
        }
    }
    UCI_CHESS960=oldMode;
    reason="7 explicit move fixtures passed: quiet, capture, en-passant, promotion, standard castling, Chess960 castling and king/rook overlap; incremental vectors, evaluation and undo match full refresh";
    return true;
}

bool verify_king_bucket_move_refresh(std::string& reason) {
    struct Case { const char* fen; const char* move; int perspective; bool bucketChange; bool mirrorChange; };
    const Case cases[]={
        {"7k/8/8/8/8/8/2P5/K7 w - - 0 1","a1b1",WHITE,true,false},
        {"7k/8/8/8/8/8/2P5/3K4 w - - 0 1","d1e1",WHITE,false,true},
        {"7k/8/8/8/8/K7/2P5/8 w - - 0 1","a3b3",WHITE,false,false},
        {"k7/8/8/8/8/8/2p5/7K b - - 0 1","a8b8",BLACK,true,false},
        {"3k4/8/8/8/8/8/2p5/7K b - - 0 1","d8e8",BLACK,false,true},
        {"8/8/k7/8/8/8/8/7K b - - 0 1","a6b6",BLACK,false,false}
    };
    for(size_t i=0;i<std::size(cases);++i) {
        Board b;
        if(!b.set_fen(cases[i].fen)) { reason="king-transition fixture FEN parse failed at case "+std::to_string(i); return false; }
        const auto legal=generate_legal(b);
        auto it=std::find_if(legal.begin(),legal.end(),[&](Move m){return move_to_uci(m)==cases[i].move;});
        if(it==legal.end()) { reason="expected legal king move missing: "+std::string(cases[i].move); return false; }
        const Move m=*it;
        if(type_of(b.sq[m.from()])!=KING) { reason="fixture move is not a king move: "+std::string(cases[i].move); return false; }
        const bool bucketChange=nnue_king_bucket(m.from(),cases[i].perspective)!=nnue_king_bucket(m.to(),cases[i].perspective);
        const bool mirrorChange=nnue_king_mirror(m.from())!=nnue_king_mirror(m.to());
        const bool refresh=nnue_king_refresh_required(m.from(),m.to(),cases[i].perspective);
        if(bucketChange!=cases[i].bucketChange || mirrorChange!=cases[i].mirrorChange || refresh!=(cases[i].bucketChange||cases[i].mirrorChange)) {
            reason="king bucket/mirror transition classification mismatch for "+std::string(cases[i].move); return false;
        }
        Accumulator parent; rebuild_accumulator(b,parent);
        Undo u=b.do_move(m);
        Accumulator incremental; update_accumulator(b,u,parent,incremental);
        Accumulator rebuilt; rebuild_accumulator(b,rebuilt);
        if(!same_accumulator(incremental,rebuilt)) { reason="king-move refresh/incremental accumulator mismatch after "+std::string(cases[i].move); return false; }
        b.undo_move(u);
        Accumulator restored; rebuild_accumulator(b,restored);
        if(!same_accumulator(parent,restored)) { reason="king-move undo failed to restore accumulator after "+std::string(cases[i].move); return false; }
    }
    reason="6 legal king-move fixtures passed: white/black bucket changes, mirror-axis crossings, and same-bucket non-refresh moves; incremental vectors and undo match full refresh";
    return true;
}

bool verify_null_move_semantics(std::string& reason) {
    Board b;
    if(!b.set_fen("rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 27 14")) {
        reason="null-move fixture FEN parse failed";
        return false;
    }
    const auto beforeKey=b.key;
    const auto beforePawnKey=b.pawn_key;
    const auto beforeNonPawn=b.non_pawn_keys;
    const auto beforeRights=b.rights;
    const auto beforeEp=b.ep;
    const auto beforeHalfmove=b.halfmove;
    const auto beforeFullmove=b.fullmove;
    const auto beforeSide=b.white_to_move;
    const auto beforeBoard=b.sq;
    Undo u=b.do_null();
    if(b.white_to_move==beforeSide || b.ep!=NO_SQ || b.halfmove!=0 || b.fullmove!=beforeFullmove) {
        reason="null move did not flip side, clear en-passant, reset halfmove clock, and preserve fullmove number";
        return false;
    }
    b.undo_move(u);
    if(b.key!=beforeKey || b.pawn_key!=beforePawnKey || b.non_pawn_keys!=beforeNonPawn
            || b.rights!=beforeRights || b.ep!=beforeEp || b.halfmove!=beforeHalfmove
            || b.fullmove!=beforeFullmove || b.white_to_move!=beforeSide || b.sq!=beforeBoard) {
        reason="null-move undo did not restore the original position state";
        return false;
    }
    reason="Java-compatible null move clears en-passant, resets halfmove clock, preserves fullmove number, and undoes exactly";
    return true;
}

bool verify_repetition_semantics(std::string& reason) {
    // Java's Score.isDoubleRepetition() treats the first prior occurrence as
    // an effective draw. Keep a rook on the board so insufficient material
    // cannot make this fixture pass for an unrelated reason.
    Board b;
    if(!b.set_fen("4k3/8/8/8/8/8/8/R3K3 w - - 0 1")) {
        reason="repetition fixture FEN parse failed";
        return false;
    }
    if(b.drawn()) {
        reason="repetition fixture unexpectedly drawn before the cycle";
        return false;
    }
    const auto initialKey=b.key;
    const auto initialBoard=b.sq;
    const int initialHalfmove=b.halfmove;
    const bool initialSide=b.white_to_move;
    const std::array<std::string,4> sequence={"e1f1","e8f8","f1e1","f8e8"};
    std::vector<Undo> undos;
    for(const auto& text:sequence) {
        const auto legal=generate_legal(b);
        auto it=std::find_if(legal.begin(),legal.end(),[&](Move m){return move_to_uci(m)==text;});
        if(it==legal.end()) {
            reason="repetition fixture contains illegal move "+text;
            return false;
        }
        undos.push_back(b.do_move(*it));
    }
    int priorMatches=0;
    const int start=std::max(0,static_cast<int>(b.key_history.size())-1-b.halfmove);
    for(int i=static_cast<int>(b.key_history.size())-3;i>=start;i-=2)
        if(b.key_history[i]==b.key)++priorMatches;
    if(priorMatches!=1 || !b.drawn()) {
        reason="one prior same-side occurrence was not recognized as Java effective draw";
        return false;
    }
    for(auto it=undos.rbegin();it!=undos.rend();++it)b.undo_move(*it);
    if(b.drawn() || b.key_history.size()!=1 || b.key!=initialKey || b.sq!=initialBoard
            || b.halfmove!=initialHalfmove || b.white_to_move!=initialSide) {
        reason="repetition undo did not restore the original non-drawn position and history";
        return false;
    }
    reason="one prior same-side position occurrence matches Java effective-draw semantics and undo restores history";
    return true;
}

bool verify_chess960(std::string& reason) {
    const bool oldMode=UCI_CHESS960; UCI_CHESS960=true;
    struct Case { const char* fen; const char* move; int kingTo; int rookFrom; int rookTo; };
    const Case cases[]={
        {"4k3/8/8/8/8/8/8/3K3R w H - 0 1","d1h1",6,7,5}, // king crosses to g1
        {"4k3/8/8/8/8/8/8/6KR w H - 0 1","g1h1",6,7,5}, // stationary king
        {"4k3/8/8/8/8/8/8/5KR1 w G - 0 1","f1g1",6,6,5}, // king/rook swap
        {"4k3/8/8/8/8/8/8/R1K5 w A - 0 1","c1a1",2,0,3} // stationary king, queenside
    };
    for(size_t i=0;i<std::size(cases);++i){
        Board b; if(!b.set_fen(cases[i].fen)){UCI_CHESS960=oldMode;reason="960 FEN parse failed at case "+std::to_string(i);return false;}
        const auto before=b.sq; const auto beforeKey=b.key; const auto beforeRights=b.rights;
        const auto legal=generate_legal(b);
        auto it=std::find_if(legal.begin(),legal.end(),[&](Move m){return m.castle()&&move_to_uci(m)==cases[i].move;});
        if(it==legal.end()){UCI_CHESS960=oldMode;reason="960 castling move not generated at case "+std::to_string(i);return false;}
        Accumulator parent; rebuild_accumulator(b,parent);
        Undo u=b.do_move(*it);
        if(b.sq[cases[i].kingTo]!=make_piece(KING,WHITE)||b.sq[cases[i].rookTo]!=make_piece(ROOK,WHITE)){
            UCI_CHESS960=oldMode;reason="960 castling placement mismatch at case "+std::to_string(i);return false;
        }
        Accumulator incremental;update_accumulator(b,u,parent,incremental);Accumulator rebuilt;rebuild_accumulator(b,rebuilt);
        if(!same_accumulator(incremental,rebuilt)){UCI_CHESS960=oldMode;reason="960 NNUE accumulator mismatch at case "+std::to_string(i);return false;}
        b.undo_move(u);
        if(b.sq!=before||b.key!=beforeKey||b.rights!=beforeRights){UCI_CHESS960=oldMode;reason="960 undo mismatch at case "+std::to_string(i);return false;}
    }
    UCI_CHESS960=oldMode;reason="Chess960 FEN, castling, overlaps, NNUE deltas and undo pass";return true;
}

int evaluate(const Board& b,const Accumulator& a) {
    int stm=b.white_to_move?WHITE:BLACK; int score=nnue_forward(a,stm);
    int knights=b.count_piece(WHITE,KNIGHT)+b.count_piece(BLACK,KNIGHT);
    int bishops=b.count_piece(WHITE,BISHOP)+b.count_piece(BLACK,BISHOP);
    int rooks=b.count_piece(WHITE,ROOK)+b.count_piece(BLACK,ROOK);
    int queens=b.count_piece(WHITE,QUEEN)+b.count_piece(BLACK,QUEEN);
    int phase=3*knights+3*bishops+5*rooks+10*queens;
    score=score*(22400+phase)/32768;
    score=score*(200-b.halfmove)/200;
    return score;
}

// --- Transposition table and Calvin-style iterative PVS search ---
enum Bound : uint8_t { BOUND_NONE=0, BOUND_UPPER=1, BOUND_LOWER=2, BOUND_EXACT=3 };
struct TTEntry {
    // Calvin Java's exact 16-byte two-long HashEntry representation:
    // key: [static eval:16][age:16][zobrist low:32]
    // val: [score:32][move:16][flag:4][pv:4][depth:8]
    uint64_t key=0;
    uint64_t value=0;
    uint32_t zobrist() const { return static_cast<uint32_t>(key); }
    uint16_t age() const { return static_cast<uint16_t>(key>>32); }
    int16_t eval() const { return static_cast<int16_t>(key>>48); }
    uint16_t move() const { return static_cast<uint16_t>(value>>16); }
    int32_t score() const { return static_cast<int32_t>(value>>32); }
    int depth() const { return static_cast<int>(value&0xffu); }
    uint8_t java_flag() const { return static_cast<uint8_t>((value>>12)&0xfu); }
    Bound bound() const {
        switch(java_flag()) { case 0:return BOUND_EXACT; case 1:return BOUND_LOWER; case 2:return BOUND_UPPER; default:return BOUND_NONE; }
    }
    bool pv() const { return ((value>>8)&0xfu)==1; }
    void set_age(uint16_t a) { key=(key&0xffff0000ffffffffULL)|(static_cast<uint64_t>(a)<<32); }
    void set_key(uint64_t zobristKey,int staticEval,uint16_t a) {
        key=(zobristKey&0xffffffffULL)|(static_cast<uint64_t>(a)<<32)|(static_cast<uint64_t>(static_cast<uint16_t>(staticEval))<<48);
    }
    void set_value(int s,uint16_t m,Bound b,int d,bool isPv) {
        uint8_t f=3; switch(b){case BOUND_EXACT:f=0;break;case BOUND_LOWER:f=1;break;case BOUND_UPPER:f=2;break;default:f=3;break;}
        const uint8_t storedDepth=static_cast<uint8_t>(std::min(d,255));
        value=(static_cast<uint64_t>(static_cast<uint32_t>(s))<<32)
             |(static_cast<uint64_t>(m)<<16)|(static_cast<uint64_t>(f)<<12)
             |(static_cast<uint64_t>(isPv?1:0)<<8)|storedDepth;
    }
};
static_assert(sizeof(TTEntry)==16,"Calvin TT entries must remain exactly 16 bytes");
class TranspositionTable {
    static constexpr size_t BUCKET_SIZE=4;
    static constexpr size_t LOCK_STRIPES=256;
    std::vector<TTEntry> table;
    uint16_t generation=0;
    // The lifecycle lock protects table storage and generation. It is shared
    // during normal access, so unrelated buckets do not serialize globally.
    mutable std::shared_mutex lifecycleMutex;
    // A stripe protects every entry in the buckets mapped to that stripe.
    // Probe remains exclusive within a stripe because Java-compatible probes
    // refresh the entry age, while independent stripes can proceed in parallel.
    mutable std::array<std::shared_mutex,LOCK_STRIPES> bucketMutexes;
    size_t bucket_index(uint64_t key) const {
        const uint64_t folded=(key^(key>>32))&0x7fffffffULL;
        return static_cast<size_t>(folded%(table.size()-(BUCKET_SIZE-1))) & ~(BUCKET_SIZE-1);
    }
    size_t lock_index(size_t first) const {
        return (first/BUCKET_SIZE)%LOCK_STRIPES;
    }
public:
    void resize(int mb){
        std::unique_lock<std::shared_mutex> lock(lifecycleMutex);
        size_t n=std::max<size_t>(BUCKET_SIZE,(static_cast<size_t>(std::clamp(mb,1,1024))*1024*1024)/16);
        n=(n/BUCKET_SIZE)*BUCKET_SIZE;
        table.assign(n,TTEntry{});generation=0;
    }
    void clear(){
        std::unique_lock<std::shared_mutex> lock(lifecycleMutex);
        std::fill(table.begin(),table.end(),TTEntry{});generation=0;
    }
    void new_search(){
        std::unique_lock<std::shared_mutex> lock(lifecycleMutex);
        ++generation;
    }
    bool probe(uint64_t key,TTEntry& out) const {
        std::shared_lock<std::shared_mutex> lifecycleLock(lifecycleMutex);
        if(table.size()<BUCKET_SIZE)return false;
        const size_t first=bucket_index(key);
        std::unique_lock<std::shared_mutex> bucketLock(bucketMutexes[lock_index(first)]);
        const uint32_t wanted=static_cast<uint32_t>(key);
        for(size_t i=first;i<first+BUCKET_SIZE;++i){
            TTEntry& e=const_cast<TTEntry&>(table[i]);
            if(e.key!=0&&e.zobrist()==wanted){e.set_age(generation);out=e;return true;}
        }
        return false;
    }
    void store(uint64_t key,Move m,int score,int eval,int depth,Bound bound,int ply,bool pv=false){
        std::shared_lock<std::shared_mutex> lifecycleLock(lifecycleMutex);
        if(table.size()<BUCKET_SIZE)return;
        const size_t first=bucket_index(key);
        std::unique_lock<std::shared_mutex> bucketLock(bucketMutexes[lock_index(first)]);
        const uint32_t wanted=static_cast<uint32_t>(key);
        // Java adjusts a TT score only when Score.isMate() accepts it.
        if(score_is_mate(score)) score += score > 0 ? -ply : ply;
        size_t replacement=first;int minDepth=std::numeric_limits<int>::max();bool replacedByAge=false;
        for(size_t i=first;i<first+BUCKET_SIZE;++i){
            TTEntry& e=table[i];
            if(e.key==0){replacement=i;break;}
            if(bound==BOUND_EXACT){replacement=i;break;}
            if(e.bound()==BOUND_NONE){replacement=i;break;}
            if(e.zobrist()==wanted){
                if(depth>=e.depth()-4){if(!m&&e.move())m.v=e.move();replacement=i;break;}
                else {if(e.depth()>=5&&e.bound()!=BOUND_EXACT){const int oldScore=e.score();e.set_value(oldScore,e.move(),e.bound(),e.depth()-1,e.pv());}return;}
            }
            if(generation>e.age()){replacedByAge=true;replacement=i;}
            if(!replacedByAge&&e.depth()<minDepth){minDepth=e.depth();replacement=i;}
        }
        table[replacement].set_key(key,eval,generation);
        table[replacement].set_value(score,m.v,bound,depth,pv);
    }
    int fill_permille() const {
        std::shared_lock<std::shared_mutex> lifecycleLock(lifecycleMutex);
        size_t filled=0;const size_t samples=std::min<size_t>(1000,table.size());
        for(size_t i=0;i<samples;++i){
            const size_t bucketFirst=(i/BUCKET_SIZE)*BUCKET_SIZE;
            std::shared_lock<std::shared_mutex> bucketLock(bucketMutexes[lock_index(bucketFirst)]);
            if(table[i].key!=0)++filled;
        }
        return static_cast<int>(filled);
    }
    size_t bytes()const{
        std::shared_lock<std::shared_mutex> lock(lifecycleMutex);
        return table.size()*sizeof(TTEntry);
    }
    static int score_from_tt(int s,int ply){return score_is_mate(s)?s+(s>0?ply:-ply):s;}

    bool verify_concurrent_stripes(std::string& reason){
        TranspositionTable test;
        test.resize(1);
        constexpr int THREAD_COUNT=8;
        std::array<uint64_t,THREAD_COUNT> keys{};
        std::array<bool,LOCK_STRIPES> used{};
        int found=0;
        for(uint64_t candidate=1;found<THREAD_COUNT&&candidate<1000000;++candidate){
            const size_t first=test.bucket_index(candidate);
            const size_t stripe=test.lock_index(first);
            if(used[stripe])continue;
            used[stripe]=true;
            keys[static_cast<size_t>(found++)]=candidate;
        }
        if(found!=THREAD_COUNT){reason="could not select independent TT lock stripes";return false;}
        std::atomic<bool> failed{false};
        std::array<std::thread,THREAD_COUNT> workers;
        for(int worker=0;worker<THREAD_COUNT;++worker){
            workers[static_cast<size_t>(worker)]=std::thread([&,worker](){
                const uint64_t key=keys[static_cast<size_t>(worker)];
                const int expectedScore=100+worker;
                for(int iteration=0;iteration<3000&&!failed.load(std::memory_order_relaxed);++iteration){
                    test.store(key,Move(0,1),expectedScore,expectedScore,12,BOUND_EXACT,0,false);
                    TTEntry entry{};
                    if(!test.probe(key,entry)||entry.score()!=expectedScore||entry.depth()!=12||entry.move()!=Move(0,1).v){
                        failed.store(true,std::memory_order_relaxed);
                        break;
                    }
                }
            });
        }
        for(auto& worker:workers)worker.join();
        if(failed.load(std::memory_order_relaxed)){reason="concurrent independent-bucket store/probe mismatch";return false;}
        reason="8 independent lock stripes passed 24,000 concurrent store/probe cycles";
        return true;
    }

    bool verify_concurrent_lifecycle(std::string& reason){
        TranspositionTable test;
        test.resize(1);
        constexpr int THREAD_COUNT=8;
        constexpr int ITERATIONS=1800;
        std::array<uint64_t,THREAD_COUNT> keys{};
        for(int i=0;i<THREAD_COUNT;++i)
            keys[static_cast<size_t>(i)]=0x13579bdf24680001ULL+static_cast<uint64_t>(i)*0x100000001ULL;
        std::atomic<bool> failed{false};
        std::atomic<uint64_t> completed{0};
        std::array<std::thread,THREAD_COUNT> workers;
        for(int worker=0;worker<THREAD_COUNT;++worker){
            workers[static_cast<size_t>(worker)]=std::thread([&,worker](){
                const uint64_t key=keys[static_cast<size_t>(worker)];
                const int expectedScore=700+worker;
                for(int iteration=0;iteration<ITERATIONS&&!failed.load(std::memory_order_relaxed);++iteration){
                    test.store(key,Move(0,1),expectedScore,expectedScore,10+worker,BOUND_EXACT,0,false);
                    TTEntry entry{};
                    // A concurrent clear or resize may legitimately make the
                    // entry absent. Any entry that is observed must be intact.
                    if(test.probe(key,entry) &&
                       (entry.score()!=expectedScore || entry.depth()!=10+worker || entry.move()!=Move(0,1).v)){
                        failed.store(true,std::memory_order_relaxed);
                        break;
                    }
                    completed.fetch_add(1,std::memory_order_relaxed);
                }
            });
        }
        // Exercise exclusive lifecycle operations while readers/writers hold
        // shared lifecycle access. The table lock must wait, not invalidate
        // storage underneath an in-flight bucket operation.
        for(int cycle=0;cycle<24;++cycle){
            if(cycle%6==0) test.resize((cycle%12==0)?2:1);
            else if(cycle%3==0) test.clear();
            else test.new_search();
        }
        for(auto& worker:workers) if(worker.joinable()) worker.join();
        if(failed.load(std::memory_order_relaxed)){
            reason="a concurrently observed TT entry had torn or mismatched fields";
            return false;
        }
        if(completed.load(std::memory_order_relaxed)!=static_cast<uint64_t>(THREAD_COUNT)*ITERATIONS){
            reason="not all concurrent TT store/probe iterations completed";
            return false;
        }
        // A generation advance is reflected by probe's age refresh, and clear
        // must leave no key reachable after all concurrent workers have joined.
        const uint64_t marker=0xabcdef0198765432ULL;
        test.store(marker,Move(0,1),321,321,9,BOUND_EXACT,0,false);
        TTEntry before{};
        if(!test.probe(marker,before)){reason="fresh marker was not found";return false;}
        test.new_search();
        TTEntry after{};
        if(!test.probe(marker,after) || after.age()==before.age()){
            reason="probe did not refresh the entry to the new generation";
            return false;
        }
        test.clear();
        if(test.probe(marker,after)){reason="clear left a reachable transposition entry";return false;}
        reason="8 workers completed 14,400 store/probe cycles during 24 clear/resize/generation operations; generation refresh and clear verified";
        return true;
    }
};

struct SearchLimits {
    int depth = MAX_PLY;
    int64_t softTimeMs = -1;
    int64_t hardTimeMs = -1;
    uint64_t nodeLimit = 0; // Soft node limit, checked between iterative-deepening iterations.
    uint64_t hardNodeLimit = 0; // Hard node limit, polled on the Java 4096-node cadence.
    bool infinite = false;
    std::vector<Move> searchMoves;
};

// Keep UCI clock allocation in one pure helper so its side-to-move selection
// and boundary behavior can be regression-tested without starting a search.
static std::pair<int64_t,int64_t> uci_clock_limits(bool whiteToMove,
        int64_t whiteTime, int64_t blackTime, int64_t whiteInc, int64_t blackInc) {
    int64_t remaining = whiteToMove ? whiteTime : blackTime;
    int64_t increment = whiteToMove ? whiteInc : blackInc;
    if (remaining <= 0) remaining = 1000;
    if (increment < 0) increment = 0;
    const int64_t base = remaining * tunable_value("TimeFactor",6) / 100
                       + increment * tunable_value("IncrementFactor",80) / 100;
    const int64_t soft = std::max<int64_t>(1, base * tunable_value("SoftTimeFactor",66) / 100);
    const int64_t hard = std::max<int64_t>(1, base * tunable_value("HardTimeFactor",199) / 100);
    return {soft,hard};
}

static bool self_test_uci_clock_limits(std::string& reason) {
    const auto white = uci_clock_limits(true,10000,5000,1000,250);
    if (white.first!=924 || white.second!=2786) { reason="white clock/increment allocation mismatch"; return false; }
    const auto black = uci_clock_limits(false,10000,5000,1000,250);
    if (black.first!=330 || black.second!=995) { reason="black clock/increment allocation mismatch"; return false; }
    const auto expired = uci_clock_limits(true,0,5000,-1,250);
    if (expired.first!=39 || expired.second!=119) { reason="zero remaining time fallback or negative increment clamp mismatch"; return false; }
    const auto tiny = uci_clock_limits(false,10000,1,1000,0);
    if (tiny.first!=1 || tiny.second!=1) { reason="minimum one-millisecond clock budget mismatch"; return false; }
    reason="white/black clock selection, increments, expired-clock fallback, and minimum budget passed";
    return true;
}
struct SearchInfo {int depth=0,seldepth=0,score=0;uint64_t nodes=0;int64_t time=0;std::vector<Move> pv;};
struct NativeSearchResult { Move best{}; int depth=0; int seldepth=0; int score=0; uint64_t nodes=0; int64_t time=0; std::vector<Move> pv; };

// Each Lazy-SMP worker owns a Searcher and its complete history tables. Align
// the whole object to a cache-line boundary and round its size accordingly so
// adjacent worker allocations cannot share a cache line at their boundaries.
class alignas(64) Searcher {
    Board& board; TranspositionTable& tt;
    std::atomic<bool>& stop;
    std::atomic<bool>& pondering;
    std::chrono::steady_clock::time_point start, hardDeadline;
    bool hasHardDeadline = false;
    int64_t softTimeMs = -1;
    int64_t hardTimeMs = -1;
    uint64_t nodeLimit = 0;
    uint64_t hardNodeLimit = 0;
    uint64_t nodes = 0;
    int seldepth = 0;
    // Calvin's Java history layout is indexed by side, moving piece, and destination.
    std::array<std::array<std::array<int16_t,64>,6>,2> quietHistory{};
    std::array<std::array<std::array<std::array<int16_t,6>,64>,6>,2> captureHistory{};
    // [side][previous piece][previous destination][current piece][current destination]
    std::vector<int16_t> continuationHistory;
    // Calvin correction-history tables: pawn hash, each side's non-pawn hash,
    // and the previous-move/piece counter-move table. Values use SCALE=64.
    std::array<std::array<int16_t,16384>,2> pawnCorrection{};
    std::array<std::array<int16_t,16384>,2> whiteNonPawnCorrection{};
    std::array<std::array<int16_t,16384>,2> blackNonPawnCorrection{};
    std::array<std::array<std::array<int16_t,64>,6>,2> counterCorrection{};
    std::array<std::array<uint16_t,2>,MAX_PLY+4> killers{};
    std::array<Move,MAX_PLY+4> stackMoves{};
    std::array<int8_t,MAX_PLY+4> stackPieceTypes{};
    std::array<uint8_t,MAX_PLY+4> stackCaptures{};
    // Java SearchStackEntry.quiet records the MovePicker classification, not
    // merely whether the board move captures. TT moves and noisy-stage quiet
    // checks are intentionally not marked quiet.
    std::array<uint8_t,MAX_PLY+4> stackMoveQuiet{};
    std::array<int,MAX_PLY+4> stackStaticEval{};
    std::array<int,MAX_PLY+4> stackRawStaticEval{};
    std::array<int,MAX_PLY+4> stackComplexity{};
    std::array<Move,MAX_PLY+4> stackExcludedMoves{};
    std::array<int,MAX_PLY+4> stackReduction{};
    std::array<int,MAX_PLY+4> stackFailHighCount{};
    std::array<int,MAX_PLY+4> stackPvDistance{};
    std::array<bool,MAX_PLY+4> stackHasStaticEval{};
    std::array<Accumulator,MAX_PLY+4> accum{};
    std::array<std::array<uint64_t,64>,64> rootMoveNodes{};
    std::vector<Move> rootSearchMoves;
    Move iterationBest{};
    int iterationBestScore = -INF;
    int rootEval = 0;
    Move previousBest{};
    int previousScore = 0;
    int bestMoveStability = 0;
    int scoreStability = 0;
    int nmpPly = 0;
    bool enforceHardLimits = false;
    bool ponderClockPaused = false;

    // UCI clocks do not run while the engine is pondering. Start the clock
    // budget when ponderhit arrives, not when the speculative search began.
    void sync_ponderhit_clock() {
        if (ponderClockPaused && !pondering.load(std::memory_order_relaxed)) {
            start = std::chrono::steady_clock::now();
            if (hasHardDeadline) {
                const int64_t hardBudget = std::max<int64_t>(1, hardTimeMs - tunable_value("UciOverhead",50));
                hardDeadline = start + std::chrono::milliseconds(hardBudget);
            }
            ponderClockPaused = false;
        }
    }

    bool should_stop() {
        sync_ponderhit_clock();
        if (stop.load(std::memory_order_relaxed)) return true;
        // Only Java thread 0 enforces hard node/time limits; helpers are aborted
        // when the main search finishes, rather than terminating the shared search.
        if(enforceHardLimits&&!pondering.load(std::memory_order_relaxed)&&(nodes&4095ULL)==0){
            if(hardNodeLimit>0&&nodes>=hardNodeLimit){stop.store(true,std::memory_order_relaxed);return true;}
            if(hasHardDeadline&&std::chrono::steady_clock::now()>=hardDeadline){stop.store(true,std::memory_order_relaxed);return true;}
        }
        return false;
    }

    bool soft_limit_reached(int depth, int score, Move bestMove) {
        sync_ponderhit_clock();
        if (pondering.load(std::memory_order_relaxed)) return false;
        if (softTimeMs < 0 && nodeLimit == 0) return false;
        if (nodeLimit > 0 && nodes >= nodeLimit) return true;
        if (softTimeMs < 0) return false;

        static constexpr double BM_STABILITY[] = {2.50, 1.20, 0.90, 0.80, 0.75};
        static constexpr double SCORE_STABILITY[] = {1.25, 1.15, 1.00, 0.94, 0.88};
        const double bestMoveScale=depth<tunable_value("BmStabilityMinDepth",0)?1.0:BM_STABILITY[std::min(bestMoveStability,4)];
        const double scoreScale=depth<tunable_value("ScoreStabilityMinDepth",0)?1.0:SCORE_STABILITY[std::min(scoreStability,4)];
        double scale=bestMoveScale*scoreScale;

        if (depth >= tunable_value("NodeTmMinDepth",5) && nodes > 0 && bestMove) {
            const double fraction = static_cast<double>(rootMoveNodes[bestMove.from()][bestMove.to()])
                                  / static_cast<double>(nodes);
            scale *= (tunable_value("NodeTmBase",170)/100.0 - fraction) * (tunable_value("NodeTmScale",151)/100.0);
        }
        if (depth >= tunable_value("ComplexityTmMinDepth",4) && !score_is_mate(score)) {
            const double complexity = (tunable_value("ComplexityTmDiffBase",80)/100.0) * std::log(static_cast<double>(depth))
                                     * std::abs(rootEval - score);
            scale *= (tunable_value("ComplexityTmScaleBase",70)/100.0) + std::min(static_cast<double>(tunable_value("ComplexityTmScaleMax",200)), std::max(0.0, complexity)) / tunable_value("ComplexityTmScaleDivisor",400);
        }
        scale = std::clamp(scale, tunable_value("SoftTimeScaleMin",12)/100.0, tunable_value("SoftTimeScaleMax",245)/100.0);
        int64_t adjusted = static_cast<int64_t>(softTimeMs * scale);
        const int64_t hardCap = std::max<int64_t>(0, hardTimeMs - tunable_value("UciOverhead",50));
        adjusted = std::min(adjusted, hardCap);
        const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - start).count();
        return elapsed >= adjusted;
    }

public:
    void clear_history() {
        quietHistory = {};
        captureHistory = {};
        std::fill(continuationHistory.begin(), continuationHistory.end(), 0);
        pawnCorrection = {}; whiteNonPawnCorrection = {}; blackNonPawnCorrection = {};
        counterCorrection = {};
        killers = {};
    }
private:

    static size_t correction_index(uint64_t key) {
        return static_cast<size_t>(key & 0x7fffffffULL) % 16384u;
    }
    static int correction_update(int oldValue, int staticEval, int score, int depth) {
        constexpr int SCALE=64, MAX=32*SCALE;
        const int delta=(score-staticEval)*SCALE;
        const int newWeight=std::min(depth+1,16);
        const int updated=(oldValue*(SCALE-newWeight)+delta*newWeight)/SCALE;
        return std::clamp(updated,-MAX,MAX);
    }
    int correction_value(int ply) const {
        const int stm=board.white_to_move?WHITE:BLACK;
        const size_t p=correction_index(board.pawn_key);
        const size_t w=correction_index(board.non_pawn_keys[WHITE]);
        const size_t b=correction_index(board.non_pawn_keys[BLACK]);
        int pawn=pawnCorrection[stm][p]*tunable_value("CorrPawnWeight",99)/100;
        int white=whiteNonPawnCorrection[stm][w]*tunable_value("CorrNonPawnWeight",100)/100;
        int black=blackNonPawnCorrection[stm][b]*tunable_value("CorrNonPawnWeight",100)/100;
        int counter=0;
        if(ply>0&&stackMoves[ply-1]&&stackPieceTypes[ply-1]>=0)
            counter=counterCorrection[stm][stackPieceTypes[ply-1]][stackMoves[ply-1].to()]*tunable_value("CorrCounterWeight",96)/100;
        return (pawn+white+black+counter)/64;
    }
    int correction_complexity(int ply) const {
        const int stm=board.white_to_move?WHITE:BLACK;
        const size_t p=correction_index(board.pawn_key);
        const size_t w=correction_index(board.non_pawn_keys[WHITE]);
        const size_t b=correction_index(board.non_pawn_keys[BLACK]);
        const int pawn=pawnCorrection[stm][p]*tunable_value("CorrPawnWeight",99)/100;
        const int white=whiteNonPawnCorrection[stm][w]*tunable_value("CorrNonPawnWeight",100)/100;
        const int black=blackNonPawnCorrection[stm][b]*tunable_value("CorrNonPawnWeight",100)/100;
        int counter=0;
        if(ply>0&&stackMoves[ply-1]&&stackPieceTypes[ply-1]>=0)
            counter=counterCorrection[stm][stackPieceTypes[ply-1]][stackMoves[ply-1].to()]*tunable_value("CorrCounterWeight",96)/100;
        return pawn*pawn+white*white+black*black+counter*counter;
    }
    void update_correction_history(int ply,int depth,int score,int staticEval) {
        const int stm=board.white_to_move?WHITE:BLACK;
        const size_t p=correction_index(board.pawn_key);
        const size_t w=correction_index(board.non_pawn_keys[WHITE]);
        const size_t b=correction_index(board.non_pawn_keys[BLACK]);
        pawnCorrection[stm][p]=static_cast<int16_t>(correction_update(pawnCorrection[stm][p],staticEval,score,depth));
        whiteNonPawnCorrection[stm][w]=static_cast<int16_t>(correction_update(whiteNonPawnCorrection[stm][w],staticEval,score,depth));
        blackNonPawnCorrection[stm][b]=static_cast<int16_t>(correction_update(blackNonPawnCorrection[stm][b],staticEval,score,depth));
        if(ply>0&&stackMoves[ply-1]&&stackPieceTypes[ply-1]>=0) {
            auto& entry=counterCorrection[stm][stackPieceTypes[ply-1]][stackMoves[ply-1].to()];
            entry=static_cast<int16_t>(correction_update(entry,staticEval,score,depth));
        }
    }
    int elapsed_ms()const{return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count());}
    static int gravity_update(int current, int bonus, int maximum) {
        int updated = current + bonus - current * std::abs(bonus) / maximum;
        return std::clamp(updated, -maximum, maximum);
    }
    size_t cont_index(int side, int prevType, int prevTo, int currType, int currTo) const {
        return (((((static_cast<size_t>(side) * 6 + prevType) * 64 + prevTo) * 6 + currType) * 64) + currTo);
    }
    int continuation_score(Move m, int pieceType, int side, int ply) const {
        int score = 0;
        for (int back : {1, 2}) {
            int at = ply - back;
            if (at < 0 || !stackMoves[at] || stackPieceTypes[at] < 0) continue;
            score += continuationHistory[cont_index(side, stackPieceTypes[at], stackMoves[at].to(), pieceType, m.to())];
        }
        return score;
    }
    int capture_history_score(const Board& b, Move m) const {
        int side = b.white_to_move ? WHITE : BLACK;
        int attacker = type_of(b.sq[m.from()]);
        int victim = m.ep() ? PAWN : (b.sq[m.to()] ? type_of(b.sq[m.to()]) : -1);
        if (attacker < 0 || victim < 0) return 0;
        return captureHistory[side][attacker][m.to()][victim];
    }
    enum class PickType { TT_MOVE, GOOD_NOISY, GOOD_QUIET, BAD_NOISY, BAD_QUIET };
    enum class PickStage { TT_MOVE, GEN_NOISY, GOOD_NOISY, KILLER, GEN_QUIET,
                           GOOD_QUIET, BAD_NOISY, BAD_QUIET,
                           QSEARCH_GEN_NOISY, QSEARCH_NOISY, END };
    struct PickedMove {
        Move move{};
        int piece = 0;
        int captured = 0;
        int score = 0;
        int historyScore = 0;
        PickType type = PickType::TT_MOVE;
        bool isGoodNoisy() const { return type == PickType::GOOD_NOISY; }
        bool isBadNoisy() const { return type == PickType::BAD_NOISY; }
        bool isQuiet() const { return type == PickType::GOOD_QUIET || type == PickType::BAD_QUIET; }
    };

    PickedMove score_for_picker(Move move, PickStage stage, bool qsearch, int ply) const {
        PickedMove scored;
        scored.move = move;
        scored.piece = board.sq[move.from()];
        const int side = board.white_to_move ? WHITE : BLACK;
        scored.captured = move.ep() ? make_piece(PAWN, 1 - side) : board.sq[move.to()];
        const bool capture = scored.captured != 0;
        if (move.promotion()) {
            scored.score = see_value(move.promo_type()) - see_value(PAWN);
            scored.type = move.promo_type() == QUEEN ? PickType::GOOD_NOISY : PickType::BAD_NOISY;
            return scored;
        }
        if (capture) {
            scored.historyScore = capture_history_score(board, move);
            scored.score = see_value(type_of(scored.captured)) + scored.historyScore / 4;
            const int divisor = std::max(1, tunable_value(qsearch ? "SeeQsNoisyDivisor" : "SeeNoisyDivisor", qsearch ? 5 : 4));
            const int offset = tunable_value(qsearch ? "SeeQsNoisyOffset" : "SeeNoisyOffset", qsearch ? 20 : -2);
            const int threshold = -scored.score / divisor + offset;
            scored.type = see_ge(board, move, threshold) ? PickType::GOOD_NOISY : PickType::BAD_NOISY;
            return scored;
        }
        const int movingType = type_of(scored.piece);
        scored.historyScore = movingType < 0 ? 0 :
            quietHistory[side][movingType][move.to()] + continuation_score(move, movingType, side, ply);
        scored.score = scored.historyScore;
        if (!qsearch && stage == PickStage::GEN_NOISY)
            scored.type = PickType::BAD_NOISY; // Quiet checks generated in the noisy phase.
        else
            scored.type = scored.historyScore >= tunable_value("GoodQuietThreshold", -217)
                ? PickType::GOOD_QUIET : PickType::BAD_QUIET;
        return scored;
    }

    bool legal_quiet_killer(Move move) {
        if (!move || move.promotion() || move.ep() || board.sq[move.to()] != 0)
            return false;
        const int us = board.white_to_move ? WHITE : BLACK;
        const int moving = board.sq[move.from()];
        if (!moving || colour_of(moving) != us)
            return false;
        const int type = type_of(moving);
        const int df = file_of(move.to()) - file_of(move.from());
        const int dr = rank_of(move.to()) - rank_of(move.from());
        if (move.castle()) {
            if (!castle_path_legal(board, move, us)) return false;
        } else {
            bool pseudo = false;
            if (type == PAWN) {
                const int dir = us == WHITE ? 1 : -1;
                pseudo = df == 0 && (dr == dir || (dr == 2 * dir && rank_of(move.from()) == (us == WHITE ? 1 : 6)
                    && board.sq[square(file_of(move.from()), rank_of(move.from()) + dir)] == 0));
            } else if (type == KNIGHT) {
                pseudo = (std::abs(df) == 1 && std::abs(dr) == 2) || (std::abs(df) == 2 && std::abs(dr) == 1);
            } else if (type == KING) {
                pseudo = std::max(std::abs(df), std::abs(dr)) == 1;
            } else if (type == BISHOP || type == ROOK || type == QUEEN) {
                const bool diagonal = std::abs(df) == std::abs(dr) && df != 0;
                const bool straight = (df == 0) != (dr == 0);
                if ((type == BISHOP && diagonal) || (type == ROOK && straight) || (type == QUEEN && (diagonal || straight))) {
                    const int sf = (df > 0) - (df < 0), sr = (dr > 0) - (dr < 0);
                    int f = file_of(move.from()) + sf, r = rank_of(move.from()) + sr;
                    pseudo = true;
                    while (f != file_of(move.to()) || r != rank_of(move.to())) {
                        if (board.sq[square(f, r)]) { pseudo = false; break; }
                        f += sf; r += sr;
                    }
                }
            }
            if (!pseudo) return false;
        }
        Undo undo = board.do_move(move);
        const bool legal = !board.in_check(us);
        board.undo_move(undo);
        return legal;
    }

    class SearchMovePicker {
        Searcher& owner;
        Board& board;
        int ply;
        Move ttMove;
        bool inCheck;
        bool qsearch;
        bool skipQuiets = false;
        PickStage stage;
        size_t moveIndex = 0;
        int killerIndex = 0;
        // One bounded scored-move store plus compact category index lists.
        // A legal chess position has fewer than 256 legal moves; the explicit
        // guard below fails loudly rather than silently dropping a move.
        static constexpr size_t PICK_CAPACITY = 256;
        std::array<PickedMove, PICK_CAPACITY> scoredMoves{};
        std::array<uint8_t, PICK_CAPACITY> goodNoisyIndex{}, badNoisyIndex{};
        std::array<uint8_t, PICK_CAPACITY> goodQuietIndex{}, badQuietIndex{}, qNoisyIndex{};
        FixedMoveBuffer generatedMoves;
        size_t scoredCount = 0;
        size_t goodNoisyCount = 0, badNoisyCount = 0;
        size_t goodQuietCount = 0, badQuietCount = 0, qNoisyCount = 0;

        void append_scored(PickedMove scored, std::array<uint8_t, PICK_CAPACITY>& indices, size_t& count) {
            if (scoredCount >= PICK_CAPACITY || count >= PICK_CAPACITY)
                throw std::runtime_error("SearchMovePicker capacity exceeded");
            indices[count++] = static_cast<uint8_t>(scoredCount);
            scoredMoves[scoredCount++] = scored;
        }

        bool special(Move move) const {
            if (move == ttMove) return true;
            if (qsearch || ply >= MAX_PLY) return false;
            const bool noisy = move.promotion() || move.ep() || board.sq[move.to()] != 0;
            if (noisy) return false;
            return owner.killers[ply][0] == move.v || owner.killers[ply][1] == move.v;
        }

        void advance(PickStage next) { stage = next; moveIndex = 0; }

        template<class MoveContainer>
        void score_generated(const MoveContainer& moves, PickStage scoringStage) {
            for (Move move : moves) {
                PickedMove scored = owner.score_for_picker(move, scoringStage, qsearch, ply);
                if (qsearch) {
                    if (inCheck || scored.isGoodNoisy()) append_scored(scored, qNoisyIndex, qNoisyCount);
                } else if (scoringStage == PickStage::GEN_NOISY) {
                    if (scored.isGoodNoisy()) append_scored(scored, goodNoisyIndex, goodNoisyCount);
                    else append_scored(scored, badNoisyIndex, badNoisyCount);
                } else {
                    if (scored.type == PickType::GOOD_QUIET) append_scored(scored, goodQuietIndex, goodQuietCount);
                    else append_scored(scored, badQuietIndex, badQuietCount);
                }
            }
        }

        bool pick_from(std::array<uint8_t, PICK_CAPACITY>& indices, size_t count, PickedMove& result) {
            while (moveIndex < count) {
                size_t best = moveIndex;
                for (size_t candidate = moveIndex + 1; candidate < count; ++candidate)
                    if (scoredMoves[indices[candidate]].score > scoredMoves[indices[best]].score) best = candidate;
                if (best != moveIndex) std::swap(indices[moveIndex], indices[best]);
                PickedMove candidate = scoredMoves[indices[moveIndex++]];
                if (special(candidate.move)) continue;
                result = candidate;
                return true;
            }
            return false;
        }

        bool pick_killer(PickedMove& result) {
            while (killerIndex < 2 && ply < MAX_PLY) {
                Move killer;
                killer.v = owner.killers[ply][killerIndex++];
                if (!killer || killer == ttMove) continue;
                const bool noisy = killer.promotion() || killer.ep() || board.sq[killer.to()] != 0;
                if (noisy || !owner.legal_quiet_killer(killer)) continue;
                result = owner.score_for_picker(killer, PickStage::KILLER, false, ply);
                return true;
            }
            return false;
        }

    public:
        SearchMovePicker(Searcher& searcher, Board& position, int searchPly, Move hashMove,
                         bool check, bool quiescence)
            : owner(searcher), board(position), ply(searchPly), ttMove(hashMove),
              inCheck(check), qsearch(quiescence),
              stage(hashMove ? PickStage::TT_MOVE : (quiescence ? PickStage::QSEARCH_GEN_NOISY : PickStage::GEN_NOISY)) {}

        void skip_quiets() { skipQuiets = true; }

        bool next(PickedMove& result) {
            for (;;) {
                switch (stage) {
                    case PickStage::TT_MOVE: {
                        advance(qsearch ? PickStage::QSEARCH_GEN_NOISY : PickStage::GEN_NOISY);
                        result.move = ttMove;
                        result.piece = board.sq[ttMove.from()];
                        result.captured = ttMove.ep() ? make_piece(PAWN, board.white_to_move ? BLACK : WHITE) : board.sq[ttMove.to()];
                        result.score = 0; result.historyScore = 0; result.type = PickType::TT_MOVE;
                        return true;
                    }
                    case PickStage::GEN_NOISY: {
                        generate_legal_filtered_into(board, MoveGenFilter::NOISY, generatedMoves);
                        score_generated(generatedMoves, PickStage::GEN_NOISY);
                        advance(PickStage::GOOD_NOISY);
                        break;
                    }
                    case PickStage::GOOD_NOISY:
                        if (pick_from(goodNoisyIndex, goodNoisyCount, result)) return true;
                        advance(PickStage::KILLER);
                        break;
                    case PickStage::KILLER:
                        if (pick_killer(result)) return true;
                        advance(PickStage::GEN_QUIET);
                        break;
                    case PickStage::GEN_QUIET: {
                        generate_legal_filtered_into(board, MoveGenFilter::QUIET, generatedMoves);
                        score_generated(generatedMoves, PickStage::GEN_QUIET);
                        advance(PickStage::GOOD_QUIET);
                        break;
                    }
                    case PickStage::GOOD_QUIET:
                        if (skipQuiets || inCheck) { advance(PickStage::BAD_NOISY); break; }
                        if (pick_from(goodQuietIndex, goodQuietCount, result)) return true;
                        advance(PickStage::BAD_NOISY);
                        break;
                    case PickStage::BAD_NOISY:
                        if (pick_from(badNoisyIndex, badNoisyCount, result)) return true;
                        advance(PickStage::BAD_QUIET);
                        break;
                    case PickStage::BAD_QUIET:
                        if (skipQuiets || inCheck) { advance(PickStage::END); break; }
                        if (pick_from(badQuietIndex, badQuietCount, result)) return true;
                        advance(PickStage::END);
                        break;
                    case PickStage::QSEARCH_GEN_NOISY: {
                        const auto filter = inCheck ? MoveGenFilter::ALL : MoveGenFilter::CAPTURES_ONLY;
                        generate_legal_filtered_into(board, filter, generatedMoves);
                        score_generated(generatedMoves, PickStage::QSEARCH_GEN_NOISY);
                        advance(PickStage::QSEARCH_NOISY);
                        break;
                    }
                    case PickStage::QSEARCH_NOISY:
                        if (pick_from(qNoisyIndex, qNoisyCount, result)) return true;
                        advance(PickStage::END);
                        break;
                    case PickStage::END:
                        return false;
                }
            }
        }
    };

    // Java's fail-low path updates only quiet history for the previous mover.
    // At that point the board is already in the child position, so the mover's
    // colour and piece type must come from the search stack, not the live board.
    void update_quiet_history_only(Move m,int side,int pieceType,int depth,bool good){
        // Calvin's quiet-history table includes kings as well as pawn through queen.
        // Fail-low updates must therefore accept the full Piece enum range.
        if(!m||side<WHITE||side>BLACK||pieceType<PAWN||pieceType>KING)return;
        const int bonus=good?std::min(tunable_value("QuietHistBonusScale",207)*depth,tunable_value("QuietHistBonusMax",1202))
                            :-std::min(tunable_value("QuietHistMalusScale",200)*depth,tunable_value("QuietHistMalusMax",1255));
        auto& qh=quietHistory[side][pieceType][m.to()];
        qh=static_cast<int16_t>(gravity_update(qh,bonus,tunable_value("QuietHistMaxScore",8033)));
    }
    void update_quiet(Move m,int ply,int depth,bool good){
        int side=board.white_to_move?WHITE:BLACK;
        int pieceType=type_of(board.sq[m.from()]);
        if(pieceType<0)return;
        int bonus = good ? std::min(tunable_value("QuietHistBonusScale",207)*depth,tunable_value("QuietHistBonusMax",1202)) : -std::min(tunable_value("QuietHistMalusScale",200)*depth,tunable_value("QuietHistMalusMax",1255));
        auto& qh=quietHistory[side][pieceType][m.to()];
        qh=static_cast<int16_t>(gravity_update(qh,bonus,tunable_value("QuietHistMaxScore",8033)));
        for(int back : {1,2}) {
            int at=ply-back;
            if(at<0||!stackMoves[at]||stackPieceTypes[at]<0)continue;
            auto& ch=continuationHistory[cont_index(side,stackPieceTypes[at],stackMoves[at].to(),pieceType,m.to())];
            int cb=good?std::min(tunable_value("ContHistBonusScale",204)*depth,tunable_value("ContHistBonusMax",1229)):-std::min(tunable_value("ContHistMalusScale",205)*depth,tunable_value("ContHistMalusMax",1067));
            ch=static_cast<int16_t>(gravity_update(ch,cb,tunable_value("ContHistMaxScore",8003)));
        }
        if(good&&ply<MAX_PLY&&killers[ply][0]!=m.v){killers[ply][1]=killers[ply][0];killers[ply][0]=m.v;}
    }
    void update_capture(Move m,int depth,bool good){
        int side=board.white_to_move?WHITE:BLACK;
        int attacker=type_of(board.sq[m.from()]);
        int victim=m.ep()?PAWN:(board.sq[m.to()]?type_of(board.sq[m.to()]):-1);
        if(attacker<0||victim<0)return;
        int bonus=good?std::min(tunable_value("CaptHistBonusScale",192)*depth,tunable_value("CaptHistBonusMax",1250)):-std::min(tunable_value("CaptHistMalusScale",211)*depth,tunable_value("CaptHistMalusMax",1185));
        auto& h=captureHistory[side][attacker][m.to()][victim];
        h=static_cast<int16_t>(gravity_update(h,bonus,tunable_value("CaptHistMaxScore",8488)));
    }
    // Stage 47: PV extraction is outside the recursive node loop, but it used
    // to allocate a fresh legal-move vector at every PV ply. Reuse one bounded
    // move buffer and reserve the returned PV once. TT probing remains guarded
    // by the table's existing exclusive lock because probe refreshes entry age.
    std::vector<Move> pv_line(int maxPly) {
        Board copy = board;
        std::vector<Move> pv;
        const int limit = std::clamp(maxPly, 0, MAX_PLY);
        pv.reserve(static_cast<size_t>(limit));
        FixedMoveBuffer legalMoves;
        for (int ply = 0; ply < limit; ++ply) {
            TTEntry entry{};
            if (!tt.probe(copy.key, entry) || !entry.move()) break;
            Move move{};
            move.v = entry.move();
            generate_legal_filtered_into(copy, MoveGenFilter::ALL, legalMoves);
            if (std::find(legalMoves.begin(), legalMoves.end(), move) == legalMoves.end()) break;
            pv.push_back(move);
            const Undo undo = copy.do_move(move);
            (void)undo;
        }
        return pv;
    }

    int qsearch(int alpha,int beta,int ply){
        if(should_stop())return alpha;
        if(ply>0&&board.drawn())return 0;
        if(ply>=MAX_PLY)return board.in_check()?0:evaluate(board,accum[ply]);
        seldepth=std::max(seldepth,ply+1);
        const bool pvNode=beta-alpha>1;
        TTEntry te{};
        const bool ttHit=tt.probe(board.key,te);
        Move hash{}; if(ttHit)hash.v=te.move();
        const bool ttPv=pvNode||(ttHit&&te.pv());
        if(!pvNode&&ttHit){
            const int ttScore=TranspositionTable::score_from_tt(te.score(),ply);
            const bool within=te.bound()==BOUND_EXACT
                ||(te.bound()==BOUND_UPPER&&ttScore<=alpha)
                ||(te.bound()==BOUND_LOWER&&ttScore>=beta);
            if(within)return ttScore;
        }
        int rawStaticEval=-INF,stand=-INF;
        Bound qBound=BOUND_UPPER;
        const bool check=board.in_check();
        if(!check){
            rawStaticEval=ttHit?te.eval():evaluate(board,accum[ply]);
            const int correction=hash?0:correction_value(ply);
            stand=rawStaticEval+correction;
            if(!ttHit)tt.store(board.key,Move{},0,rawStaticEval,0,BOUND_NONE,0,ttPv);
            if(ttHit){
                const int ttScore=TranspositionTable::score_from_tt(te.score(),ply);
                const bool canUse=te.bound()==BOUND_EXACT
                    ||(te.bound()==BOUND_LOWER&&ttScore>=rawStaticEval)
                    ||(te.bound()==BOUND_UPPER&&ttScore<=rawStaticEval);
                if(canUse)stand=ttScore;
            }
            if(stand>=beta){
                if(!ttHit||te.bound()==BOUND_NONE)
                    tt.store(board.key,Move{},stand,rawStaticEval,0,BOUND_LOWER,ply,ttPv);
                return stand;
            }
            if(stand>alpha)alpha=stand;
        }
        int bestScore=check?-INF:stand;
        Move qBestMove{};
        const int futilityScore=bestScore+tunable_value("QsFpMargin",116);
        SearchMovePicker movePicker(*this, board, ply, hash, check, true);
        int moveCount=0;
        PickedMove picked;
        while(movePicker.next(picked)){
            Move m=picked.move;
            const int movingType=type_of(picked.piece);
            const bool capture=picked.captured!=0;
            const bool promotion=m.promotion();
            const bool quiet=picked.isQuiet();
            const int capturedType=capture?type_of(picked.captured):-1;
            ++moveCount;
            const bool recapture=ply>0&&stackMoves[ply-1]&&stackMoves[ply-1].to()==m.to();
            if(!check&&capture&&!promotion&&!recapture&&capturedType>=0
                    &&stand+see_value(capturedType)+tunable_value("DpMargin",108)<alpha)continue;
            if(!check&&capture&&!recapture&&futilityScore<=alpha&&!see_ge(board,m,1)){
                bestScore=std::max(bestScore,futilityScore);
                continue;
            }
            if(!check&&!recapture&&!see_ge(board,m,tunable_value("QsSeeThreshold",-42)))continue;
            if(check&&moveCount>1&&quiet&&!score_is_mate(bestScore))break;
            Undo undo=board.do_move(m);
            ++nodes;
            stackMoves[ply]=m;
            stackPieceTypes[ply]=static_cast<int8_t>(movingType);
            stackCaptures[ply]=static_cast<uint8_t>(capture);
            update_accumulator(board,undo,accum[ply],accum[ply+1]);
            const int score=-qsearch(-beta,-alpha,ply+1);
            board.undo_move(undo);
            stackMoves[ply]=Move{};
            stackPieceTypes[ply]=-1;
            stackCaptures[ply]=0;
            if(score>bestScore)bestScore=score;
            if(score>alpha){
                alpha=score;
                qBestMove=m;
                qBound=BOUND_EXACT;
                if(alpha>=beta){qBound=BOUND_LOWER;break;}
            }
        }
        if(check&&moveCount==0)return -MATE+ply;
        if(bestScore>=beta&&!score_is_mate(bestScore)&&!score_is_mate(beta)){
            bestScore=(bestScore+beta)/2;
            qBound=BOUND_LOWER;
        }
        if(!should_stop())tt.store(board.key,qBestMove,bestScore,rawStaticEval,0,qBound,ply,ttPv);
        return bestScore;
    }

    int search(int depth,int ply,int alpha,int beta,bool pvNode,bool cutNode=false){
        if(should_stop())return alpha;
        // Calvin Java derives PV status from the current window at every node.
        // A caller can request a full-window re-search when alpha is already
        // beta-1; in that case the window is still null and the node is not PV.
        // Do not trust a propagated flag that can disagree with the live window.
        pvNode = (beta - alpha > 1);
        const bool inCheck=board.in_check();
        if(depth<=0&&!inCheck)return qsearch(alpha,beta,ply);
        if(depth<0)depth=0;
        if(ply>0&&board.drawn())return 0;
        seldepth=std::max(seldepth,ply+1);
        if(ply>=MAX_PLY)return inCheck?0:evaluate(board,accum[ply]);
        const bool rootNode=ply==0;
        if(ply<MAX_PLY){killers[ply+1]={0,0};stackFailHighCount[ply+2]=0;}
        alpha=std::max(alpha,-MATE+ply);beta=std::min(beta,MATE-ply);if(alpha>=beta)return alpha;
        stackPvDistance[ply]=pvNode?0:(ply>0?stackPvDistance[ply-1]+1:0);
        const int priorReduction=rootNode?0:stackReduction[ply-1];
        const bool parentPvNode=stackPvDistance[ply]==1;
        const Move excludedMove=stackExcludedMoves[ply];
        const bool singularSearch=static_cast<bool>(excludedMove);
        Move ttMove{};
        TTEntry te{};
        const bool ttHit=!singularSearch&&tt.probe(board.key,te);
        const bool ttPv=pvNode||(ttHit&&te.pv());
        bool ttPrune=false;
        if(ttHit){
            ttMove.v=te.move();
            const int ttScore=TranspositionTable::score_from_tt(te.score(),ply);
            if(!rootNode&&te.depth()>=depth+(pvNode?2:0)&&(ttScore<=alpha||cutNode)){
                const bool within=te.bound()==BOUND_EXACT
                    ||(te.bound()==BOUND_UPPER&&ttScore<=alpha)
                    ||(te.bound()==BOUND_LOWER&&ttScore>=beta);
                if(within){
                    ttPrune=true;
                    if(!pvNode)return ttScore;
                    --depth;
                } else if(depth<=tunable_value("TtExtDepth",6)) {
                    ++depth;
                }
            }
        }
        // Internal iterative reductions match Calvin's PV/cut-node and TT-depth conditions.
        if(!rootNode&&(pvNode||cutNode)&&(!ttHit||!ttMove||te.depth()<depth-tunable_value("IirDepth",4))&&depth>=tunable_value("IirDepth",4))--depth;
        if(depth<=0&&!inCheck)return qsearch(alpha,beta,ply);

        int rawStaticEval=-INF,uncorrectedEval=-INF,staticEval=-INF,complexity=0;
        if(singularSearch){
            staticEval=stackStaticEval[ply];
        } else if(!inCheck){
            rawStaticEval=ttHit?te.eval():evaluate(board,accum[ply]);
            uncorrectedEval=rawStaticEval;
            const int correction=ttMove?0:correction_value(ply);
            complexity=correction_complexity(ply);
            staticEval=rawStaticEval+correction;
            if(!ttHit)tt.store(board.key,Move{},0,rawStaticEval,0,BOUND_NONE,0,ttPv);
            if(ttHit){
                const int ttScore=TranspositionTable::score_from_tt(te.score(),ply);
                const bool canUse=(te.bound()==BOUND_EXACT)
                    ||(te.bound()==BOUND_LOWER&&ttScore>=rawStaticEval)
                    ||(te.bound()==BOUND_UPPER&&ttScore<=rawStaticEval);
                if(canUse){staticEval=ttScore;uncorrectedEval=ttScore;}
            }
        }
        if(!singularSearch){
            stackStaticEval[ply]=staticEval;
            stackRawStaticEval[ply]=rawStaticEval;
            stackComplexity[ply]=complexity;
            stackHasStaticEval[ply]=!inCheck&&score_is_defined(staticEval);
        }

        // Calvin dynamic policy: reward/punish the previous quiet move based on the
        // current and previous static evaluations.
        if(!singularSearch&&!inCheck&&!rootNode&&stackMoves[ply-1]&&stackMoveQuiet[ply-1]
                &&stackHasStaticEval[ply-1]
                &&stackPieceTypes[ply-1]>=0){
            const int previousSide=1-(board.white_to_move?WHITE:BLACK);
            const int dynamicBonus=std::clamp(-tunable_value("DynamicPolicyMult",10)*(staticEval+stackStaticEval[ply-1]),tunable_value("DynamicPolicyMin",-93),tunable_value("DynamicPolicyMax",199));
            auto& qh=quietHistory[previousSide][stackPieceTypes[ply-1]][stackMoves[ply-1].to()];
            qh=static_cast<int16_t>(gravity_update(qh,dynamicBonus,tunable_value("QuietHistMaxScore",8033)));
        }
        // Hindsight extension: recover part of a parent reduction when the child
        // static evaluation says the position is substantially improving.
        if(!singularSearch&&!inCheck&&!rootNode&&priorReduction>=tunable_value("HindsightExtensionLimit",3)&&stackHasStaticEval[ply-1]
                &&staticEval+stackStaticEval[ply-1]<tunable_value("HindsightEvalDiff",2))++depth;

        // Java Searcher defines improving as false at the root; only non-root
        // nodes consult the two-/four-ply static-evaluation history.
        bool improving=false;
        if(!rootNode&&!inCheck&&staticEval>=-MATE&&staticEval<=MATE){
            if(ply>1&&stackHasStaticEval[ply-2])improving=staticEval>stackStaticEval[ply-2];
            else if(ply>3&&stackHasStaticEval[ply-4])improving=staticEval>stackStaticEval[ply-4];
            else improving=true;
        }
        const bool opponentWorsening=!rootNode&&!inCheck
                &&staticEval+stackStaticEval[ply-1]>1;

        // Pre-move pruning: source defaults for reverse futility, razoring and
        // verified null-move pruning.
        if(!singularSearch&&!pvNode&&!inCheck){
            const int rfpMargin=depth*tunable_value("RfpMargin",64)-(improving?tunable_value("RfpImprovingMargin",60):tunable_value("RfpNotImprovingMargin",-2))-(opponentWorsening?tunable_value("RfpWorseningMargin",13):tunable_value("RfpNotWorseningMargin",-1))+(parentPvNode?tunable_value("RfpParentPvMargin",16):tunable_value("RfpNotParentPvMargin",-4));
            if(depth<=tunable_value("RfpDepth",9)&&!score_is_mate(alpha)&&staticEval-rfpMargin>=beta)
                return beta+(staticEval-beta)/3;
            if(depth<=tunable_value("RazorDepth",4)&&staticEval+tunable_value("RazorMargin",473)*depth<alpha){int razor=qsearch(alpha,alpha+1,ply);if(razor<alpha)return razor;}
            if(ply>=nmpPly&&ply>0&&stackMoves[ply-1]
                    &&depth>=tunable_value("NmpDepth",0)&&!score_is_mate(beta)
                    &&board.has_non_pawn_material(board.white_to_move?WHITE:BLACK)
                    &&staticEval>=beta&&(!ttHit||cutNode
                    ||TranspositionTable::score_from_tt(te.score(),ply)>=beta)){
                Undo nu=board.do_null();accum[ply+1]=accum[ply];
                int r=tunable_value("NmpBase",3)+depth/tunable_value("NmpDivisor",2)+std::min(tunable_value("NmpEvalMaxReduction",4),std::max(0,(staticEval-beta)/tunable_value("NmpEvalScale",204)));
                int score=-search(depth-r,ply+1,-beta,-beta+1,false,!cutNode);
                board.undo_move(nu);
                ++nodes;
                if(score>=beta){
                    if(nmpPly>0||depth<=14)return score_is_mate(score)?beta:score;
                    nmpPly=(3*(depth-r)/4)+ply;
                    int verify=search(depth-r,ply,beta-1,beta,false,true);
                    nmpPly=0;
                    if(verify>=beta)return score;
                }
            }
        }
        SearchMovePicker movePicker(*this, board, ply, ttMove, inCheck, false);
        int best=-INF,moveCount=0;Move bestMove{};int quietTried=0,captureTried=0;
        Bound searchBound=BOUND_UPPER;
        std::array<Move,16> quietsTried{}, capturesTried{};
        PickedMove picked;
        while (movePicker.next(picked)) {
            Move m = picked.move;
            if (singularSearch && m == excludedMove) continue;
            if (rootNode && !rootSearchMoves.empty() &&
                std::find(rootSearchMoves.begin(), rootSearchMoves.end(), m) == rootSearchMoves.end()) continue;
            const uint64_t nodesBeforeMove = nodes;
            const int movingType = type_of(picked.piece);
            const bool capture = picked.captured != 0;
            const bool quiet = picked.isQuiet();
            const int side = board.white_to_move ? WHITE : BLACK;
            const bool goodNoisy = picked.isGoodNoisy();
            const bool badNoisy = picked.isBadNoisy();
            const bool isMateScore = score_is_mate(best);
            const int histScore = picked.historyScore;
            ++moveCount;

            int extension=inCheck?1:0;
            int reduction=0;
            const int lmrMinMoves=(pvNode?tunable_value("LmrMinPvMoves",4):tunable_value("LmrMinMoves",3))+(rootNode?1:0);
            const bool doLmr=depth>=tunable_value("LmrDepth",2)&&moveCount>=lmrMinMoves&&(!goodNoisy||!ttPv);
            if(doLmr){
                const int tableReduction=lmr_table_reduction(capture,depth,moveCount);
                int r=tableReduction*1024;
                r-=ttPv?tunable_value("LmrPvNode",1264):0;
                r+=cutNode?tunable_value("LmrCutNode",1910):0;
                r+=!improving?tunable_value("LmrNotImproving",275):0;
                r+=std::min(stackPvDistance[ply]*tunable_value("LmrPvDistanceMult",63),tunable_value("LmrPvDistanceMax",742));
                r-=static_cast<int>((histScore/(quiet?tunable_value("LmrQuietHistoryDiv",3419):tunable_value("LmrNoisyHistoryDiv",3257)))*1024);
                const int lmrFutilityMargin=tunable_value("LmrFutileMargin",101)+depth*tunable_value("LmrFutileScale",80)+histScore/tunable_value("LmrFutileHistDivisor",71);
                r+=(staticEval+lmrFutilityMargin<=alpha)?tunable_value("LmrFutile",966):0;
                r+=(ply>0&&stackFailHighCount[ply-1]>2)?tunable_value("LmrCutoffCount",1088):0;
                r-=complexity/tunable_value("LmrComplexityDivisor",6096);
                reduction=std::max(0,r/1024);
            }
            const int reducedDepth=depth-reduction;

            // Calvin's quiet futility, history, and late-move pruning thresholds.
            if(!pvNode&&!rootNode&&quiet&&!inCheck&&reducedDepth<=tunable_value("FpDepth",8)){
                const int fpMargin=tunable_value("FpMargin",96)+reducedDepth*tunable_value("FpScale",76)+histScore/tunable_value("FpHistDivisor",87)-moveCount*tunable_value("FpMoveMultiplier",3);
                if(staticEval+fpMargin<=alpha){movePicker.skip_quiets();continue;}
            }
            if(!rootNode&&quiet&&reducedDepth<=tunable_value("HpMaxDepth",5)&&histScore < tunable_value("HpMargin",-2366)*depth+tunable_value("HpOffset",-1007)){movePicker.skip_quiets();continue;}
            if(!pvNode&&!rootNode&&quiet&&!inCheck&&depth<=tunable_value("LmpDepth",8)){
                int threshold=(tunable_value("LmpBase",3)+depth*tunable_value("LmpScale",39))/10;
                if(improving||staticEval>=beta)threshold=(tunable_value("LmpImprovingBase",1)+depth*tunable_value("LmpImprovingScale",87))/10;
                if(moveCount>=threshold){movePicker.skip_quiets();continue;}
            }
            const int badNoisyMargin=staticEval+tunable_value("BnpScale",113)*depth+tunable_value("BnpOffset",383)*moveCount/tunable_value("BnpDivisor",133);
            if(!inCheck&&depth<tunable_value("BnpDepth",6)&&badNoisy&&badNoisyMargin<=alpha){
                if(!score_is_mate(best)&&best<=badNoisyMargin)best=badNoisyMargin;
                break;
            }
            if(!pvNode&&!rootNode&&depth<=tunable_value("SeeMaxDepth",10)&&moveCount>1&&!goodNoisy&&!isMateScore){
                const int seeThreshold=quiet?tunable_value("SeeQuietMargin",-43)*depth:tunable_value("SeeNoisyMargin",-26)*depth*depth;
                if(!see_ge(board,m,seeThreshold-histScore/tunable_value("SeeHistoryDivisor",128)))continue;
            }

            // Singular extension / multi-extension / negative extension.
            if(!rootNode&&!singularSearch&&m==ttMove&&ttHit&&te.bound()!=BOUND_UPPER
                    &&depth>=tunable_value("SeDepth",8)&&te.depth()>=depth-tunable_value("SeTtDepthMargin",3)){
                const int ttScore=TranspositionTable::score_from_tt(te.score(),ply);
                const int singularBeta=std::max(-MATE+1,ttScore-depth*tunable_value("SeBetaMargin",31)/16);
                const int singularDepth=(depth-tunable_value("SeReductionOffset",1))/tunable_value("SeReductionDivisor",3);
                stackExcludedMoves[ply]=m;
                const int singularScore=search(singularDepth,ply,singularBeta-1,singularBeta,false,cutNode);
                stackExcludedMoves[ply]=Move{};
                if(singularScore<singularBeta){
                    extension=(!pvNode&&singularScore<singularBeta-tunable_value("SeDoubleExtMargin",19))?2:1;
                } else if(ttScore>=beta) extension=-3;
                else if(cutNode) extension=-2;
                else if(ttScore<=alpha) extension=-1;
            }

            Undo u=board.do_move(m);
            ++nodes;
            stackMoves[ply]=m;
            stackPieceTypes[ply]=static_cast<int8_t>(movingType);
            stackCaptures[ply]=static_cast<uint8_t>(capture);
            stackMoveQuiet[ply]=static_cast<uint8_t>(quiet);
            stackReduction[ply]=reduction;
            update_accumulator(board,u,accum[ply],accum[ply+1]);
            const int childDepth=depth+extension-1;
            // Java mutates newDepth after its LMR re-search adjustment and
            // reuses that adjusted depth for the subsequent PV full-window
            // search. Keep the same per-move mutable depth here; reverting to
            // childDepth for the PV search made some nodes one ply too deep.
            int adjustedChildDepth=childDepth;
            int score=0;
            if(doLmr){
                score=-search(childDepth-reduction,ply+1,-alpha-1,-alpha,false,true);
                stackReduction[ply]=0;
                if(score>alpha&&reduction>0){
                    const int deeper=(score>best+tunable_value("LmrDeeperBase",37)+tunable_value("LmrDeeperScale",5)*adjustedChildDepth)?1:0;
                    const int shallower=(score<best+adjustedChildDepth)?1:0;
                    adjustedChildDepth+=deeper-shallower;
                    score=-search(adjustedChildDepth,ply+1,-alpha-1,-alpha,false,!cutNode);
                    if(quiet&&(score<=alpha||score>=beta)){
                        const int cb=score>=beta?std::min(tunable_value("ContHistBonusScale",204)*depth,tunable_value("ContHistBonusMax",1229)):-std::min(tunable_value("ContHistMalusScale",205)*depth,tunable_value("ContHistMalusMax",1067));
                        for(int back:{1,2}){
                            const int at=ply-back;
                            if(at<0||!stackMoves[at]||stackPieceTypes[at]<0)continue;
                            // Java calls updateContHistory while the move is still made,
                            // so its colour argument is the post-move side-to-move.
                            auto& ch=continuationHistory[cont_index(1-side,stackPieceTypes[at],stackMoves[at].to(),movingType,m.to())];
                            ch=static_cast<int16_t>(gravity_update(ch,cb,tunable_value("ContHistMaxScore",8003)));
                        }
                    }
                }
            } else if(!pvNode||moveCount>1){
                score=-search(childDepth,ply+1,-alpha-1,-alpha,false,!cutNode);
            }
            if(pvNode&&(moveCount==1||score>alpha))
                score=-search(adjustedChildDepth,ply+1,-beta,-alpha,true,false);
            board.undo_move(u);
            stackMoves[ply]=Move{};
            stackPieceTypes[ply]=-1;
            stackCaptures[ply]=0;
            stackMoveQuiet[ply]=0;
            stackReduction[ply]=0;
            if(rootNode)rootMoveNodes[m.from()][m.to()]+=(nodes-nodesBeforeMove);
            if(should_stop())return alpha;
            if(score>best)best=score;
            if(score>alpha){
                bestMove=m;
                alpha=score;
                // Java tracks the TT bound from live alpha updates. A score can
                // exceed the original window alpha without raising alpha after
                // static-eval initialization; that remains an UPPER bound.
                searchBound=alpha>=beta?BOUND_LOWER:BOUND_EXACT;
                if(rootNode){iterationBest=m;iterationBestScore=score;}
                if(alpha>=beta){
                    const int historyDepth=depth+(staticEval<=alpha?1:0)+(best>beta+tunable_value("BetaHistoryBonusMargin",53)?1:0);
                    const bool bestCapture=m.ep()||board.sq[m.to()]!=0;
                    if(!bestCapture){
                        update_quiet(m,ply,historyDepth,true);
                        for(int i=0;i<quietTried;++i)update_quiet(quietsTried[static_cast<size_t>(i)],ply,historyDepth,false);
                    } else if(capture){
                        update_capture(m,historyDepth,true);
                    }
                    for(int i=0;i<captureTried;++i)update_capture(capturesTried[static_cast<size_t>(i)],historyDepth,false);
                    ++stackFailHighCount[ply];
                    break;
                }
                // Alpha raise reduction: after an alpha-improving move, slightly
                // lower the remaining move-loop depth in Calvin's configured band.
                if(depth>tunable_value("AlphaReductionMinDepth",2)&&depth<tunable_value("AlphaReductionMaxDepth",12)&&!score_is_mate(score))--depth;
            }
            if(m!=bestMove){
                // Match Java's SearchStackEntry arrays exactly: when the fixed
                // capture array is full, its else-if falls through to the quiet
                // array even for a capture move. This is quirky, but it affects
                // subsequent history updates and therefore search ordering.
                if(capture&&captureTried<16){capturesTried[static_cast<size_t>(captureTried++)]=m;}
                else if(quietTried<16){quietsTried[static_cast<size_t>(quietTried++)]=m;}
            }
        }
        if(moveCount==0)return singularSearch?alpha:(inCheck?-MATE+ply:0);
        Bound bound=searchBound;
        if(bound==BOUND_UPPER&&ply>0&&stackMoves[ply-1]&&!stackCaptures[ply-1]&&!stackMoves[ply-1].promotion())
            update_quiet_history_only(stackMoves[ply-1],1-(board.white_to_move?WHITE:BLACK),stackPieceTypes[ply-1],depth,true);
        const bool bestIsQuiet=!bestMove||(!bestMove.promotion()&&!bestMove.ep()&&!board.sq[bestMove.to()]);
        if(!singularSearch&&!inCheck&&score_is_defined(best)&&bestIsQuiet
                &&!(bound==BOUND_LOWER&&uncorrectedEval>=best)
                &&!(bound==BOUND_UPPER&&uncorrectedEval<=best))
            update_correction_history(ply,depth,best,staticEval);
        if(!should_stop()&&!singularSearch&&!ttPrune)tt.store(board.key,bestMove,best,rawStaticEval,depth,bound,ply,ttPv);
        if(ply==0&&bestMove)iterationBest=bestMove;
        return best;
    }

public:
#ifdef CALVIN_SEARCH_DEBUG
    void debug_print_root_nodes() const {
        for (Move move : generate_legal(const_cast<Board&>(board))) {
            const uint64_t count = rootMoveNodes[move.from()][move.to()];
            std::cerr << "ROOTMOVE " << move_to_uci(move) << " " << count << "\n";
        }
    }
#endif
    Searcher(Board& b,TranspositionTable& t,std::atomic<bool>& s,std::atomic<bool>& p):board(b),tt(t),stop(s),pondering(p),continuationHistory(2u*6u*64u*6u*64u,0){stackPieceTypes.fill(-1);}
    NativeSearchResult run(const SearchLimits& limits, bool mainThread,
                           std::chrono::steady_clock::time_point searchStart) {
        start = searchStart;
        ponderClockPaused = pondering.load(std::memory_order_relaxed);
        enforceHardLimits = mainThread;
        softTimeMs = limits.softTimeMs;
        hardTimeMs = limits.hardTimeMs;
        nodeLimit=limits.nodeLimit;
        hardNodeLimit=limits.hardNodeLimit;
        hasHardDeadline=hardTimeMs>=0&&!limits.infinite;
        if (hasHardDeadline) {
            const int64_t hardBudget = std::max<int64_t>(1, hardTimeMs - tunable_value("UciOverhead",50));
            hardDeadline = start + std::chrono::milliseconds(hardBudget);
        }
        nodes = 0;
        seldepth = 0;
        rootMoveNodes = {};
        nmpPly = 0;
        stackMoves = {};
        stackPieceTypes.fill(-1);
        stackCaptures = {};
        stackMoveQuiet = {};
        stackStaticEval = {};
        stackRawStaticEval = {};
        stackComplexity = {};
        stackExcludedMoves = {};
        stackReduction = {};
        stackFailHighCount = {};
        stackPvDistance = {};
        stackHasStaticEval = {};
        rootSearchMoves = limits.searchMoves;
        previousBest = Move{};
        previousScore = 0;
        bestMoveStability = 0;
        scoreStability = 0;
        rebuild_accumulator(board, accum[0]);
        rootEval = evaluate(board, accum[0]);

        auto rootMoves = generate_legal(board);
        if (!limits.searchMoves.empty()) {
            rootMoves.erase(std::remove_if(rootMoves.begin(), rootMoves.end(), [&](Move m) {
                return std::find(limits.searchMoves.begin(), limits.searchMoves.end(), m) == limits.searchMoves.end();
            }), rootMoves.end());
        }
        if(rootMoves.empty()){
            if(mainThread&&UCI_OUTPUT_ENABLED.load(std::memory_order_relaxed))
                std::cout<<"info error no legal moves"<<std::endl;
            NativeSearchResult none; none.depth=1; none.score=0; none.nodes=0; none.seldepth=0; none.time=elapsed_ms();
            return none;
        }
        if(rootMoves.size()==1){
            NativeSearchResult only; only.best=rootMoves.front(); only.score=rootEval; only.depth=1;
            only.seldepth=0; only.nodes=0; only.time=elapsed_ms();
            if(mainThread){SearchInfo info;info.depth=1;info.seldepth=0;info.score=rootEval;info.nodes=0;info.time=only.time;print_info(info);}
            return only;
        }

        Move best = rootMoves[0];
        int prevScore = 0;
        int completedDepth = 0;
        int resultDepth = 1;
        int alpha = -INF, beta = INF;
        int window=tunable_value("AspDeltaBase",12),windowExpansions=0,aspirationReduction=0;
        const int maxDepth=std::clamp(limits.depth,1,MAX_PLY);
        for(int depth=1;depth<maxDepth&&!should_stop();++depth){
            resultDepth=depth;
            // Match Java's soft-limit check before every iterative-deepening iteration.
            if(!limits.infinite&&soft_limit_reached(depth,prevScore,best))break;
            seldepth=0;
            int score = -INF;
            bool completed = false;
            do {
                iterationBest = Move{};
                iterationBestScore = -INF;
                score = search(std::max(1,depth-aspirationReduction),0,alpha,beta,true,false);
                if (stop.load()) break;
                if(depth>tunable_value("AspMinDepth",4)&&score<=alpha){
                    beta=(alpha+beta)/2;alpha=std::max(-INF,alpha-window);
                    window=window*tunable_value("AspAlphaWideningFactor",137)/100;
                    ++windowExpansions;aspirationReduction=0;continue;
                }
                if(depth>tunable_value("AspMinDepth",4)&&score>=beta){
                    beta=std::min(INF,beta+window);
                    window=window*tunable_value("AspBetaWideningFactor",135)/100;
                    ++windowExpansions;aspirationReduction=std::min(tunable_value("AspMaxReduction",0),aspirationReduction+1);continue;
                }
                completed=true;
                break;
            } while (!stop.load());

            if (!stop.load() && completed && iterationBest) {
                // Java ThreadData has no previous best move/score during the first
                // completed iteration. The native root-move fallback is only for
                // safe bestmove output and must not count as stability evidence.
                if(completedDepth>0){
                    bestMoveStability=(best==iterationBest)?bestMoveStability+1:0;
                    scoreStability=std::abs(score-prevScore)<=10?scoreStability+1:0;
                }
                best=iterationBest;
                previousBest = best;
                previousScore = score;
                prevScore = score;

                SearchInfo info;
                info.depth = depth;
                info.seldepth = seldepth;
                info.score = score;
                info.nodes = nodes;
                info.time = elapsed_ms();
                info.pv = pv_line(20);
                completedDepth = depth;
                if(mainThread) print_info(info);

                if(depth>tunable_value("AspMinDepth",4)){
                    windowExpansions/=2;
                    const bool tooManyExpansions=windowExpansions>=tunable_value("AspDeltaMinExpansions",4);
                    window=tunable_value("AspDeltaBase",12)+tunable_value("AspDeltaScale",6)*(tooManyExpansions?1:0);
                    alpha=std::max(-INF,score-window);beta=std::min(INF,score+window);
                }
            }
            if (stop.load() || !completed) break;
            if (score_is_mate(score)) {
                // Java exits on mate before incrementing ThreadData.depth.
                // Report the completed mating iteration, not the next depth.
                resultDepth=depth;
                break;
            }
            resultDepth=depth+1;
        }

        NativeSearchResult result;
        result.best=best; result.depth=resultDepth; result.seldepth=seldepth;
        result.score=prevScore; result.nodes=nodes; result.time=elapsed_ms();
        result.pv=pv_line(20);
        return result;
    }
    bool verify_move_picker(std::string& reason) {
        const auto savedKillers = killers[0];
        killers[0] = {0, 0};
        const bool check = board.in_check();
        const auto legal = generate_legal(board);
        std::vector<uint16_t> expected;
        expected.reserve(legal.size());
        for (Move move : legal) expected.push_back(move.v);
        std::sort(expected.begin(), expected.end());

        auto collect = [&](SearchMovePicker& picker) {
            std::vector<uint16_t> seen;
            PickedMove move;
            while (picker.next(move)) seen.push_back(move.move.v);
            std::sort(seen.begin(), seen.end());
            return seen;
        };

        const auto noisyMoves = generate_legal_filtered(board, MoveGenFilter::NOISY);
        const auto quietMoves = generate_legal_filtered(board, MoveGenFilter::QUIET);
        std::vector<uint16_t> noisySet, quietSet, partition;
        for (Move move : noisyMoves) noisySet.push_back(move.v);
        for (Move move : quietMoves) quietSet.push_back(move.v);
        std::sort(noisySet.begin(), noisySet.end());
        std::sort(quietSet.begin(), quietSet.end());
        partition = noisySet;
        partition.insert(partition.end(), quietSet.begin(), quietSet.end());
        std::sort(partition.begin(), partition.end());
        if (std::adjacent_find(noisySet.begin(), noisySet.end()) != noisySet.end()
            || std::adjacent_find(quietSet.begin(), quietSet.end()) != quietSet.end()
            || std::adjacent_find(partition.begin(), partition.end()) != partition.end()
            || partition != expected) {
            killers[0] = savedKillers;
            reason = "Java NOISY/QUIET filters do not form an exact, duplicate-free partition";
            return false;
        }
        int discoveredQuietChecks = 0;
        for (Move move : legal) {
            const bool capture = move.ep() || board.sq[move.to()] != 0;
            if (!check && !capture && !move.promotion() && move_gives_check(board, move)
                && !java_noisy_check_destination(board, move)) {
                ++discoveredQuietChecks;
                if (std::binary_search(noisySet.begin(), noisySet.end(), move.v)
                    || !std::binary_search(quietSet.begin(), quietSet.end(), move.v)) {
                    killers[0] = savedKillers;
                    reason = "discovered-check move does not follow Java direct-check filter semantics";
                    return false;
                }
            }
        }

        SearchMovePicker pvs(*this, board, 0, Move{}, check, false);
        if (collect(pvs) != expected) {
            killers[0] = savedKillers;
            reason = "PVS lazy stages do not emit every legal move exactly once";
            return false;
        }

        // Force one legal quiet move through the dedicated killer stage. It must
        // be removed from whichever generated array would otherwise contain it.
        Move forcedKiller{};
        if (!check) {
            for (Move move : legal) {
                const bool capture = move.ep() || board.sq[move.to()] != 0;
                if (!capture && !move.promotion()) { forcedKiller = move; break; }
            }
        }
        if (forcedKiller) {
            killers[0][0] = forcedKiller.v;
            SearchMovePicker killerPicker(*this, board, 0, Move{}, check, false);
            if (collect(killerPicker) != expected) {
                killers[0] = savedKillers;
                reason = "quiet killer was duplicated or lost between generated and killer stages";
                return false;
            }

            SearchMovePicker skipPicker(*this, board, 0, Move{}, check, false);
            skipPicker.skip_quiets();
            const auto skipSeen = collect(skipPicker);
            std::vector<uint16_t> skipExpected;
            for (Move move : legal) {
                const bool capture = move.ep() || board.sq[move.to()] != 0;
                if (check || capture || move.promotion() || move == forcedKiller
                    || java_noisy_check_destination(board, move))
                    skipExpected.push_back(move.v);
            }
            std::sort(skipExpected.begin(), skipExpected.end());
            if (skipSeen != skipExpected) {
                killers[0] = savedKillers;
                reason = "skipQuiets did not preserve noisies/checks and the already-dedicated killer";
                return false;
            }
        }

        const auto qFilter = check ? MoveGenFilter::ALL : MoveGenFilter::CAPTURES_ONLY;
        const auto qCandidates = generate_legal_filtered(board, qFilter);
        std::vector<uint16_t> qExpected;
        for (Move move : qCandidates) {
            const PickedMove scored = score_for_picker(move, PickStage::QSEARCH_GEN_NOISY, true, 0);
            if (check || scored.isGoodNoisy()) qExpected.push_back(move.v);
        }
        std::sort(qExpected.begin(), qExpected.end());
        SearchMovePicker qpicker(*this, board, 0, Move{}, check, true);
        if (collect(qpicker) != qExpected) {
            killers[0] = savedKillers;
            reason = "quiescent picker does not match captures/promotions/SEE selection";
            return false;
        }
        killers[0] = savedKillers;
        reason = "Java NOISY/QUIET partition, PVS, killer, skipQuiets and quiescent stages verified; discovered quiet checks="
                 + std::to_string(discoveredQuietChecks);
        return true;
    }

    static std::mutex& output_mutex(){static std::mutex m;return m;}

    static std::string ansi_pad(std::string value, size_t width) {
        if (value.size() < width) value.insert(0, width - value.size(), ' ');
        return value;
    }

    static std::string pretty_search_line(int depth, int seldepth, int score,
                                          int64_t time, uint64_t nodes, uint64_t nps,
                                          float hashfull, const std::vector<Move>& pv) {
        constexpr const char* RED="\x1b[31m";
        constexpr const char* GREEN="\x1b[32m";
        constexpr const char* BLUE="\x1b[34m";
        constexpr const char* GRAY="\x1b[90m";
        constexpr const char* ITALIC_ON="\x1b[3m";
        constexpr const char* ITALIC_OFF="\x1b[23m";
        constexpr const char* RESET="\x1b[0m";

        std::ostringstream depthText, seldepthText, scoreText, timeText, nodesText, hashText;
        depthText << depth;
        seldepthText << seldepth;
        std::string formattedScore;
        if (score_is_mate(score)) {
            int moves = std::max((MATE - std::abs(score)) / 2, 1);
            if (score < 0) moves = -moves;
            scoreText << 'M' << moves;
            formattedScore = ansi_pad(scoreText.str(), 7);
        } else {
            const float scoreFloat = static_cast<float>(score) / 100.0f;
            scoreText.imbue(std::locale::classic());
            scoreText << std::fixed << std::setprecision(2) << scoreFloat;
            const std::string number = scoreText.str();
            const size_t padding = number.size() < 7 ? 7 - number.size() : 0;
            formattedScore = std::string(padding, ' ') + (scoreFloat >= 0.0f ? "+" : " ") + number;
        }
        timeText << time << "ms";
        const uint64_t knodes = nodes / 1000;
        nodesText << knodes << "kn";
        const uint64_t knps = nps / 1000;
        hashText.imbue(std::locale::classic());
        hashText << std::fixed << std::setprecision(1) << (hashfull / 10.0f);

        const char* scoreColour = score > 0 ? GREEN : (score < 0 ? RED : "");
        std::ostringstream out;
        out << ' ' << BLUE << ansi_pad(depthText.str(), 3) << RESET
            << "  " << GRAY << ansi_pad(seldepthText.str(), 3) << RESET
            << "  " << scoreColour << formattedScore << RESET
            << "  " << GRAY << ansi_pad(timeText.str(), 10) << RESET
            << "  " << GRAY << ansi_pad(nodesText.str(), 12) << RESET
            << "  " << GRAY << ansi_pad(std::to_string(knps), 8) << "kn/s" << RESET
            << "   " << GRAY << ansi_pad(hashText.str(), 5) << "%" << RESET
            << "   " << ITALIC_ON;
        for (size_t i = 0; i < pv.size(); ++i) {
            if (i) out << "  ";
            out << move_to_uci(pv[i]);
        }
        out << ITALIC_OFF;
        return out.str();
    }

    static std::string pretty_banner() {
        constexpr const char* CYAN="\x1b[36m";
        constexpr const char* YELLOW="\x1b[33m";
        constexpr const char* RED="\x1b[31m";
        constexpr const char* RESET="\x1b[0m";
        const std::string dots="...............................................";
        std::ostringstream out;
        out << "        " << CYAN << dots << "\n"
            << "       " << dots << "\n"
            << "      " << dots << "\n"
            << "     " << dots << "\n"
            << "    ............" << RESET << " Calvin, " << RED << "**************" << CYAN << "............\n"
            << "   ............" << YELLOW << "****** " << RESET << "a chess engine. " << CYAN << "............\n"
            << "  " << dots << "\n"
            << " " << dots << "\n"
            << dots << RESET << "\n";
        return out.str();
    }

    static bool standard_streams_are_terminal() {
#if defined(_WIN32)
        return _isatty(_fileno(stdin)) != 0 && _isatty(_fileno(stdout)) != 0;
#else
        return isatty(STDIN_FILENO) != 0 && isatty(STDOUT_FILENO) != 0;
#endif
    }

    static void print_engine_info(bool pretty) {
        if (pretty) {
            std::cout << "\n" << pretty_banner() << "\n"
                      << "\x1b[31mEngine\x1b[0m: Calvin 6.1.1\n"
                      << "\x1b[31mAuthor\x1b[0m: Dan Kelsey\n"
                      << "\x1b[31mSource\x1b[0m: https://github.com/kelseyde/calvin-chess-engine\n\n"
                      << "type \x1b[33m'help'\x1b[0m for a list of commands\n\n";
        } else {
            // Keep the UCI protocol stream clean: engine branding is diagnostic
            // output and must not precede the required `id`/`uciok` handshake.
            std::cerr << "Calvin by Dan Kelsey" << std::endl;
        }
    }

    void print_info(const SearchInfo& i){
        if(!UCI_OUTPUT_ENABLED.load(std::memory_order_relaxed)) return;
        std::lock_guard<std::mutex> lock(output_mutex());
        const uint64_t nps = i.time > 0 ? (i.nodes / static_cast<uint64_t>(i.time)) * 1000 : 0;
        if (UCI_PRETTY_ENABLED.load(std::memory_order_relaxed)) {
            std::cout << pretty_search_line(i.depth, i.seldepth, i.score, i.time,
                                            i.nodes, nps, static_cast<float>(tt.fill_permille()), i.pv)
                      << std::endl;
            return;
        }
        std::cout << "info depth " << i.depth << " seldepth " << i.seldepth << " score ";
        if(score_is_mate(i.score)){int mate=(i.score>0?1:-1)*((MATE-std::abs(i.score)+1)/2);std::cout<<"mate "<<mate;}
        else std::cout<<"cp "<<i.score;
        std::cout<<" nodes "<<i.nodes<<" nps "<<nps<<" time "<<i.time<<" hashfull "<<tt.fill_permille()<<" pv";
        for(Move m:i.pv) std::cout<<' '<<move_to_uci(m);
        std::cout<<std::endl;
    }
};

static_assert(alignof(Searcher) >= 64, "worker Searcher must be cache-line aligned");
static_assert(sizeof(Searcher) % 64 == 0, "worker Searcher size must not share a trailing cache line");

static bool verify_searcher_cacheline_isolation(std::string& reason) {
    Board firstBoard, secondBoard;
    TranspositionTable firstTable, secondTable;
    std::atomic<bool> firstStop{false}, secondStop{false};
    std::atomic<bool> firstPonder{false}, secondPonder{false};
    auto first = std::make_unique<Searcher>(firstBoard, firstTable, firstStop, firstPonder);
    auto second = std::make_unique<Searcher>(secondBoard, secondTable, secondStop, secondPonder);
    const auto firstAddress = reinterpret_cast<std::uintptr_t>(first.get());
    const auto secondAddress = reinterpret_cast<std::uintptr_t>(second.get());
    if ((firstAddress % 64u) != 0u || (secondAddress % 64u) != 0u) {
        reason = "worker Searcher allocation is not 64-byte aligned";
        return false;
    }
    const auto firstEnd = firstAddress + sizeof(Searcher);
    const auto secondEnd = secondAddress + sizeof(Searcher);
    if (!(firstEnd <= secondAddress || secondEnd <= firstAddress)) {
        reason = "independent worker Searcher storage overlaps";
        return false;
    }
    reason = "independent worker histories are separately allocated; Searcher alignment=64 bytes, object size="
             + std::to_string(sizeof(Searcher)) + " bytes";
    return true;
}

std::mutex& output_mutex() { static std::mutex m; return m; }

struct TrainingWorker {
    Board board;
    TranspositionTable tt;
    std::atomic<bool> stop{false};
    std::atomic<bool> pondering{false};
    std::unique_ptr<Searcher> searcher;
    TrainingWorker(){tt.resize(64);searcher=std::make_unique<Searcher>(board,tt,stop,pondering);}
};

struct NativeTunable { const char* name; int value,min,max,step; int defaultValue=value; };
static std::array<NativeTunable,128> NATIVE_TUNABLES = {{
        {"AspMinDepth",4,0,8,1},
        {"AspDeltaBase",12,0,20,5},
        {"AspDeltaScale",6,0,25,5},
        {"AspDeltaMinExpansions",4,0,8,1},
        {"AspAlphaWideningFactor",137,110,200,10},
        {"AspMaxReduction",0,0,5,1},
        {"NmpDepth",0,0,6,1},
        {"NmpBase",3,0,6,1},
        {"NmpDivisor",2,1,4,1},
        {"NmpEvalScale",204,0,400,25},
        {"NmpEvalMaxReduction",4,2,5,1},
        {"FpDepth",8,0,8,1},
        {"FpMargin",96,0,500,25},
        {"FpScale",76,0,100,5},
        {"FpHistDivisor",87,1,1000,25},
        {"FpMoveMultiplier",3,0,10,1},
        {"SeeMaxDepth",10,6,12,1},
        {"SeeQuietMargin",-43,-250,-10,25},
        {"SeeNoisyMargin",-26,-250,-10,25},
        {"SeeNoisyOffset",-2,-100,200,50},
        {"SeeNoisyDivisor",4,2,6,1},
        {"SeeQsNoisyOffset",20,-100,200,50},
        {"SeeQsNoisyDivisor",5,2,6,1},
        {"SeeHistoryDivisor",128,50,250,25},
        {"QsFpMargin",116,0,250,10},
        {"QsSeeThreshold",-42,-300,300,100},
        {"RfpDepth",9,0,12,1},
        {"RfpMargin",64,0,150,25},
        {"RfpImprovingMargin",60,0,150,25},
        {"RfpNotImprovingMargin",-2,-50,0,10},
        {"RfpWorseningMargin",13,0,100,15},
        {"RfpNotWorseningMargin",-1,-50,0,10},
        {"RfpParentPvMargin",16,0,75,20},
        {"RfpNotParentPvMargin",-4,-50,0,10},
        {"LmrDepth",2,0,8,1},
        {"LmrBase",92,50,100,5},
        {"LmrDivisor",309,200,400,10},
        {"LmrCapBase",93,50,100,5},
        {"LmrCapDivisor",307,200,400,10},
        {"LmrMinMoves",3,2,5,1},
        {"LmrMinPvMoves",4,2,5,1},
        {"LmrPvNode",1264,0,2048,150},
        {"LmrPvDistanceMult",63,0,256,64},
        {"LmrPvDistanceMax",742,0,2048,256},
        {"LmrCutNode",1910,0,3072,150},
        {"LmrNotImproving",275,0,2048,150},
        {"LmrFutile",966,0,2048,150},
        {"LmrCutoffCount",1088,0,2048,150},
        {"LmrQuietHistoryDiv",3419,1536,6144,1000},
        {"LmrNoisyHistoryDiv",3257,1536,6144,1000},
        {"LmrFutileMargin",101,0,500,25},
        {"LmrFutileScale",80,0,100,5},
        {"LmrFutileHistDivisor",71,1,1000,25},
        {"LmrComplexityDivisor",6096,1536,8192,512},
        {"LmrDeeperBase",37,20,100,10},
        {"LmrDeeperScale",5,3,12,1},
        {"LmpDepth",8,0,16,1},
        {"LmpBase",3,0,50,10},
        {"LmpScale",39,10,80,10},
        {"LmpImprovingBase",1,0,50,10},
        {"LmpImprovingScale",87,10,100,10},
        {"IirDepth",4,0,8,1},
        {"DpMargin",108,0,250,10},
        {"RazorDepth",4,0,8,1},
        {"RazorMargin",473,0,600,10},
        {"HpMaxDepth",5,0,10,1},
        {"HpMargin",-2366,-4000,-100,50},
        {"HpOffset",-1007,-3000,0,50},
        {"BnpDepth",6,0,8,1},
        {"BnpOffset",383,280,480,25},
        {"BnpScale",113,50,300,25},
        {"BnpDivisor",133,80,200,25},
        {"CorrPawnWeight",99,0,200,20},
        {"CorrNonPawnWeight",100,0,200,20},
        {"CorrCounterWeight",96,0,200,20},
        {"SeDepth",8,0,10,1},
        {"SeTtDepthMargin",3,2,6,1},
        {"SeBetaMargin",31,12,40,4},
        {"SeReductionOffset",1,0,3,1},
        {"SeReductionDivisor",3,1,4,1},
        {"SeDoubleExtMargin",19,0,32,5},
        {"TtExtDepth",6,0,12,1},
        {"HindsightExtensionLimit",3,2,5,1},
        {"HindsightEvalDiff",2,-100,100,20},
        {"AlphaReductionMinDepth",2,0,6,1},
        {"AlphaReductionMaxDepth",12,8,16,1},
        {"DynamicPolicyMult",10,0,20,2},
        {"DynamicPolicyMin",-93,-100,0,25},
        {"DynamicPolicyMax",199,75,200,25},
        {"BetaHistoryBonusMargin",53,0,100,10},
        {"GoodQuietThreshold",-217,-2048,2048,256},
        {"QuietHistBonusMax",1202,100,2000,100},
        {"QuietHistBonusScale",207,50,400,25},
        {"QuietHistMalusMax",1255,100,2000,100},
        {"QuietHistMalusScale",200,50,400,25},
        {"QuietHistMaxScore",8033,1000,12000,100},
        {"CaptHistBonusMax",1250,100,2000,100},
        {"CaptHistBonusScale",192,50,400,25},
        {"CaptHistMalusMax",1185,100,2000,100},
        {"CaptHistMalusScale",211,50,400,25},
        {"CaptHistMaxScore",8488,1000,12000,100},
        {"ContHistBonusMax",1229,100,2000,100},
        {"ContHistBonusScale",204,50,400,25},
        {"ContHistMalusMax",1067,100,2000,100},
        {"ContHistMalusScale",205,50,400,25},
        {"ContHistMaxScore",8003,1000,12000,100},
        {"SeeValuePawn",102,0,200,10},
        {"SeeValueKnight",320,0,500,10},
        {"SeeValueBishop",338,0,500,10},
        {"SeeValueRook",493,0,1000,10},
        {"SeeValueQueen",906,0,1500,10},
        {"TimeFactor",6,3,10,1},
        {"IncrementFactor",80,50,100,5},
        {"SoftTimeFactor",66,50,70,10},
        {"HardTimeFactor",199,150,250,10},
        {"SoftTimeScaleMin",12,10,25,2},
        {"SoftTimeScaleMax",245,100,250,50},
        {"UciOverhead",50,0,1000,50},
        {"NodeTmMinDepth",5,0,10,1},
        {"NodeTmBase",170,100,200,10},
        {"NodeTmScale",151,100,200,10},
        {"ComplexityTmMinDepth",4,0,10,1},
        {"ComplexityTmDiffBase",80,50,100,10},
        {"ComplexityTmScaleBase",70,50,100,10},
        {"ComplexityTmScaleMax",200,100,300,10},
        {"ComplexityTmScaleDivisor",400,300,500,10},
        {"BmStabilityMinDepth",0,0,10,1},
        {"ScoreStabilityMinDepth",0,0,10,1}
}};
static std::string lower_ascii(std::string s){std::transform(s.begin(),s.end(),s.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});return s;}
static NativeTunable* find_tunable(const std::string& name){
    static const auto index=[](){std::unordered_map<std::string,NativeTunable*> map;map.reserve(NATIVE_TUNABLES.size());for(auto& t:NATIVE_TUNABLES)map.emplace(t.name,&t);return map;}();
    const auto it=index.find(name);return it==index.end()?nullptr:it->second;
}
int tunable_value(const char* name,int fallback){const auto* t=find_tunable(name);return t?t->value:fallback;}
int see_value(int type){static const char* names[6]={"SeeValuePawn","SeeValueKnight","SeeValueBishop","SeeValueRook","SeeValueQueen",nullptr};static const int defaults[6]={102,320,338,493,906,0};return type>=0&&type<5?tunable_value(names[type],defaults[type]):0;}

static int lmr_table_reduction(bool capture, int depth, int moveCount) {
    const float base = capture ? static_cast<float>(tunable_value("LmrCapBase",93)) / 100.0f
                               : static_cast<float>(tunable_value("LmrBase",92)) / 100.0f;
    const float divisor = capture ? static_cast<float>(tunable_value("LmrCapDivisor",307)) / 100.0f
                                  : static_cast<float>(tunable_value("LmrDivisor",309)) / 100.0f;
    return static_cast<int>(std::lround(static_cast<double>(base)
        + (std::log(static_cast<double>(moveCount)) * std::log(static_cast<double>(depth)))
            / static_cast<double>(divisor)));
}

static const std::array<const char*,50> CALVIN_BENCH_FENS = {{
    "r3k2r/2pb1ppp/2pp1q2/p7/1nP1B3/1P2P3/P2N1PPP/R2QK2R w KQkq a6 0 14",
    "4rrk1/2p1b1p1/p1p3q1/4p3/2P2n1p/1P1NR2P/PB3PP1/3R1QK1 b - - 2 24",
    "r3qbrk/6p1/2b2pPp/p3pP1Q/PpPpP2P/3P1B2/2PB3K/R5R1 w - - 16 42",
    "6k1/1R3p2/6p1/2Bp3p/3P2q1/P7/1P2rQ1K/5R2 b - - 4 44",
    "8/8/1p2k1p1/3p3p/1p1P1P1P/1P2PK2/8/8 w - - 3 54",
    "7r/2p3k1/1p1p1qp1/1P1Bp3/p1P2r1P/P7/4R3/Q4RK1 w - - 0 36",
    "r1bq1rk1/pp2b1pp/n1pp1n2/3P1p2/2P1p3/2N1P2N/PP2BPPP/R1BQ1RK1 b - - 2 10",
    "3r3k/2r4p/1p1b3q/p4P2/P2Pp3/1B2P3/3BQ1RP/6K1 w - - 3 87",
    "2r4r/1p4k1/1Pnp4/3Qb1pq/8/4BpPp/5P2/2RR1BK1 w - - 0 42",
    "4q1bk/6b1/7p/p1p4p/PNPpP2P/KN4P1/3Q4/4R3 b - - 0 37",
    "2q3r1/1r2pk2/pp3pp1/2pP3p/P1Pb1BbP/1P4Q1/R3NPP1/4R1K1 w - - 2 34",
    "1r2r2k/1b4q1/pp5p/2pPp1p1/P3Pn2/1P1B1Q1P/2R3P1/4BR1K b - - 1 37",
    "r3kbbr/pp1n1p1P/3ppnp1/q5N1/1P1pP3/P1N1B3/2P1QP2/R3KB1R b KQkq b3 0 17",
    "8/6pk/2b1Rp2/3r4/1R1B2PP/P5K1/8/2r5 b - - 16 42",
    "1r4k1/4ppb1/2n1b1qp/pB4p1/1n1BP1P1/7P/2PNQPK1/3RN3 w - - 8 29",
    "8/p2B4/PkP5/4p1pK/4Pb1p/5P2/8/8 w - - 29 68",
    "3r4/ppq1ppkp/4bnp1/2pN4/2P1P3/1P4P1/PQ3PBP/R4K2 b - - 2 20",
    "5rr1/4n2k/4q2P/P1P2n2/3B1p2/4pP2/2N1P3/1RR1K2Q w - - 1 49",
    "1r5k/2pq2p1/3p3p/p1pP4/4QP2/PP1R3P/6PK/8 w - - 1 51",
    "q5k1/5ppp/1r3bn1/1B6/P1N2P2/BQ2P1P1/5K1P/8 b - - 2 34",
    "r1b2k1r/5n2/p4q2/1ppn1Pp1/3pp1p1/NP2P3/P1PPBK2/1RQN2R1 w - - 0 22",
    "r1bqk2r/pppp1ppp/5n2/4b3/4P3/P1N5/1PP2PPP/R1BQKB1R w KQkq - 0 5",
    "r1bqr1k1/pp1p1ppp/2p5/8/3N1Q2/P2BB3/1PP2PPP/R3K2n b Q - 1 12",
    "r1bq2k1/p4r1p/1pp2pp1/3p4/1P1B3Q/P2B1N2/2P3PP/4R1K1 b - - 2 19",
    "r4qk1/6r1/1p4p1/2ppBbN1/1p5Q/P7/2P3PP/5RK1 w - - 2 25",
    "r7/6k1/1p6/2pp1p2/7Q/8/p1P2K1P/8 w - - 0 32",
    "r3k2r/ppp1pp1p/2nqb1pn/3p4/4P3/2PP4/PP1NBPPP/R2QK1NR w KQkq - 1 5",
    "3r1rk1/1pp1pn1p/p1n1q1p1/3p4/Q3P3/2P5/PP1NBPPP/4RRK1 w - - 0 12",
    "5rk1/1pp1pn1p/p3Brp1/8/1n6/5N2/PP3PPP/2R2RK1 w - - 2 20",
    "8/1p2pk1p/p1p1r1p1/3n4/8/5R2/PP3PPP/4R1K1 b - - 3 27",
    "8/4pk2/1p1r2p1/p1p4p/Pn5P/3R4/1P3PP1/4RK2 w - - 1 33",
    "8/5k2/1pnrp1p1/p1p4p/P6P/4R1PK/1P3P2/4R3 b - - 1 38",
    "8/8/1p1kp1p1/p1pr1n1p/P6P/1R4P1/1P3PK1/1R6 b - - 15 45",
    "8/8/1p1k2p1/p1prp2p/P2n3P/6P1/1P1R1PK1/4R3 b - - 5 49",
    "8/8/1p4p1/p1p2k1p/P2npP1P/4K1P1/1P6/3R4 w - - 6 54",
    "8/8/1p4p1/p1p2k1p/P2n1P1P/4K1P1/1P6/6R1 b - - 6 59",
    "8/5k2/1p4p1/p1pK3p/P2n1P1P/6P1/1P6/4R3 b - - 14 63",
    "8/1R6/1p1K1kp1/p6p/P1p2P1P/6P1/1Pn5/8 w - - 0 67",
    "1rb1rn1k/p3q1bp/2p3p1/2p1p3/2P1P2N/PP1RQNP1/1B3P2/4R1K1 b - - 4 23",
    "4rrk1/pp1n1pp1/q5p1/P1pP4/2n3P1/7P/1P3PB1/R1BQ1RK1 w - - 3 22",
    "r2qr1k1/pb1nbppp/1pn1p3/2ppP3/3P4/2PB1NN1/PP3PPP/R1BQR1K1 w - - 4 12",
    "2r2k2/8/4P1R1/1p6/8/P4K1N/7b/2B5 b - - 0 55",
    "6k1/5pp1/8/2bKP2P/2P5/p4PNb/B7/8 b - - 1 44",
    "2rqr1k1/1p3p1p/p2p2p1/P1nPb3/2B1P3/5P2/1PQ2NPP/R1R4K w - - 3 25",
    "r1b2rk1/p1q1ppbp/6p1/2Q5/8/4BP2/PPP3PP/2KR1B1R b - - 2 14",
    "6r1/5k2/p1b1r2p/1pB1p1p1/1Pp3PP/2P1R1K1/2P2P2/3R4 w - - 1 36",
    "rnbqkb1r/pppppppp/5n2/8/2PP4/8/PP2PPPP/RNBQKBNR b KQkq c3 0 2",
    "2rr2k1/1p4bp/p1q1p1p1/4Pp1n/2PB4/1PN3P1/P3Q2P/2RR2K1 w - f6 0 20",
    "3br1k1/p1pn3p/1p3n2/5pNq/2P1p3/1PN3PP/P2Q1PB1/4R1K1 w - - 0 23",
    "2r2b2/5p2/5k2/p1r1pP2/P2pB3/1P3P2/K1P3R1/7R w - - 23 93"
}};

static NativeSearchResult select_parallel_result(const std::vector<NativeSearchResult>& results,
                                                  size_t* selectedIndex = nullptr) {
    // ParallelSearcher.selectResult() folds from an empty depth-0 result and
    // chooses the later result on equal depth. Preserve that exact tie rule.
    NativeSearchResult selected{};
    uint64_t totalNodes = 0;
    size_t chosen = 0;
    bool haveResult = false;
    for (size_t i = 0; i < results.size(); ++i) {
        const auto& result = results[i];
        totalNodes += result.nodes;
        if (!haveResult || result.depth >= selected.depth) {
            selected = result;
            chosen = i;
            haveResult = true;
        }
    }
    selected.nodes = totalNodes;
    if (selectedIndex) *selectedIndex = chosen;
    return selected;
}

#ifdef CALVIN_TESTING
static bool self_test_parallel_result_selection(std::string& reason) {
    auto makeResult=[](int depth,int seldepth,int score,uint64_t nodes,int64_t time,Move best,
                       std::vector<Move> pv) {
        NativeSearchResult r;
        r.depth=depth; r.seldepth=seldepth; r.score=score; r.nodes=nodes;
        r.time=time; r.best=best; r.pv=std::move(pv);
        return r;
    };
    const Move m0(12,28), m1(11,27), m2(6,21), m3(1,18);
    const std::vector<NativeSearchResult> results={
        makeResult(10,14,25,100,110,m0,{m0,m1}),
        makeResult(12,18,-35,200,220,m1,{m1,m2}),
        makeResult(12,21,42,300,330,m2,{m2,m3}),
        makeResult(9,11,90,400,440,m3,{m3})
    };
    size_t selectedIndex=99;
    const NativeSearchResult selected=select_parallel_result(results,&selectedIndex);
    if(selectedIndex!=2 || selected.depth!=12 || selected.seldepth!=21 ||
       selected.score!=42 || selected.time!=330 || selected.best!=m2 ||
       selected.pv!=std::vector<Move>({m2,m3})) {
        reason="highest-depth selection or later-equal-depth tie-break changed";
        return false;
    }
    if(selected.nodes!=1000) {
        reason="aggregate node count does not equal the sum of worker nodes";
        return false;
    }
    const std::vector<NativeSearchResult> equalDepth={
        makeResult(7,8,1,3,4,m0,{m0}),
        makeResult(7,9,2,5,6,m1,{m1}),
        makeResult(7,10,3,7,8,m2,{m2})
    };
    const auto tied=select_parallel_result(equalDepth,&selectedIndex);
    if(selectedIndex!=2 || tied.best!=m2 || tied.score!=3 || tied.nodes!=15) {
        reason="all-equal-depth tie-break or node aggregation changed";
        return false;
    }
    const std::vector<NativeSearchResult> empty;
    const auto none=select_parallel_result(empty,&selectedIndex);
    if(selectedIndex!=0 || none.best || none.depth!=0 || none.nodes!=0) {
        reason="empty worker-result handling changed";
        return false;
    }
    const auto withoutIndex=select_parallel_result(results,nullptr);
    if(withoutIndex.best!=m2 || withoutIndex.nodes!=1000) {
        reason="optional selected-index output changed result selection";
        return false;
    }
    reason="parallel result depth priority, later-tie selection, PV preservation, and aggregate nodes";
    return true;
}
#endif // CALVIN_TESTING

class UCIEngine {
    Board board;
    TranspositionTable tt;
    int hashMb=16;
    int threads=1;
    std::atomic<bool> stop{false};
    std::atomic<bool> pondering{false};
    bool ponderEnabled=false;
    bool prettyEnabled=false;
    std::vector<std::unique_ptr<Board>> threadBoards;
    std::vector<std::unique_ptr<Searcher>> searchers;
    std::thread worker;
    bool quit=false;

    void finish_search(){if(worker.joinable()){stop.store(true);worker.join();}}
    void clear_parallel_history(){
        // ParallelSearcher.clearHistory() clears the shared TT as well as each
        // worker's private history/evaluation state. Searcher::clear_history()
        // alone intentionally does not own the shared table.
        tt.clear();
        for(auto& searcher:searchers) searcher->clear_history();
    }
    void reset_new_game(){
        finish_search();
        pondering.store(false,std::memory_order_relaxed);
        board.set_startpos();
        clear_parallel_history();
    }
    void rebuild_searchers(){
        searchers.clear(); threadBoards.clear();
        threadBoards.reserve(static_cast<size_t>(threads)); searchers.reserve(static_cast<size_t>(threads));
        for(int i=0;i<threads;++i){
            threadBoards.push_back(std::make_unique<Board>(board));
            searchers.push_back(std::make_unique<Searcher>(*threadBoards.back(),tt,stop,pondering));
        }
    }
    void run_parallel(const SearchLimits& limits){
        const auto searchStart=std::chrono::steady_clock::now();
        std::vector<NativeSearchResult> results(searchers.size());
        std::vector<std::string> workerErrors(searchers.size());
        std::vector<std::thread> workers; workers.reserve(searchers.size());
        std::atomic<bool> startGate{false};
        for(size_t i=0;i<searchers.size();++i){
            *threadBoards[i]=board;
            workers.emplace_back([&,i]{
                while(!startGate.load(std::memory_order_acquire)) std::this_thread::yield();
                try {
#ifdef CALVIN_TEST_WORKER_FAILURE
                    // Test-only, one-shot fault injection. The static guard
                    // lets the regression run a healthy follow-up search in
                    // the same process after exercising the exception path.
                    // This block is absent from release builds.
                    static std::atomic<bool> failureInjected{false};
                    if(const char* failWorker=std::getenv("CALVIN_TEST_THROW_WORKER")) {
                        char* end=nullptr;
                        const long requested=std::strtol(failWorker,&end,10);
                        bool expected=false;
                        if(end!=failWorker && *end=='\0' && requested==static_cast<long>(i)
                           && failureInjected.compare_exchange_strong(expected,true,
                               std::memory_order_acq_rel,std::memory_order_relaxed))
                            throw std::runtime_error("injected parallel worker failure");
                    }
#endif
                    results[i]=searchers[i]->run(limits,i==0,searchStart);
                    // Calvin's ParallelSearcher aborts all helper searchers when
                    // its main-thread iterative search returns normally.
                    if(i==0) stop.store(true,std::memory_order_release);
                } catch (const std::exception& e) {
                    // A failed worker must cancel its peers immediately. Without
                    // this, a failed main worker can leave helper searches alive
                    // indefinitely (notably for `go infinite`).
                    stop.store(true,std::memory_order_release);
                    // Java's initThread catches worker exceptions and substitutes
                    // a legal fallback result instead of terminating the process.
                    workerErrors[i]=e.what();
                    try {
                        Board fallbackBoard=board;
                        const auto legal=generate_legal(fallbackBoard);
                        if(!legal.empty()) results[i].best=legal.front();
                    } catch (...) {
                        results[i].best=Move{};
                    }
                } catch (...) {
                    stop.store(true,std::memory_order_release);
                    workerErrors[i]="unknown native worker exception";
                    try {
                        Board fallbackBoard=board;
                        const auto legal=generate_legal(fallbackBoard);
                        if(!legal.empty()) results[i].best=legal.front();
                    } catch (...) {
                        results[i].best=Move{};
                    }
                }
            });
        }
        startGate.store(true,std::memory_order_release);
        for(auto& thread:workers) if(thread.joinable()) thread.join();
#ifdef CALVIN_SEARCH_DEBUG
        searchers[0]->debug_print_root_nodes();
#endif
        size_t selectedThread=0;
        NativeSearchResult selected=select_parallel_result(results,&selectedThread);
        for(size_t i=0;i<workerErrors.size();++i) {
            if(!workerErrors[i].empty() && UCI_OUTPUT_ENABLED.load(std::memory_order_relaxed))
                std::cout<<"info error "<<workerErrors[i]<<std::endl;
        }
#ifdef CALVIN_SEARCH_DEBUG
        for(size_t i=0;i<results.size();++i) {
            const auto& r=results[i];
            std::cerr<<"PARALLEL_THREAD "<<i<<" depth="<<r.depth<<" score="<<r.score
                     <<" move="<<(r.best?move_to_uci(r.best):"0000")<<" nodes="<<r.nodes
                     <<" seldepth="<<r.seldepth<<"\n";
        }
        std::cerr<<"PARALLEL_RESULT selected="<<selectedThread<<" depth="<<selected.depth
                 <<" score="<<selected.score<<" move="<<(selected.best?move_to_uci(selected.best):"0000")
                 <<" nodes="<<selected.nodes<<" seldepth="<<selected.seldepth<<"\n";
#endif
        tt.new_search();
        std::lock_guard<std::mutex> lock(output_mutex());
        std::cout<<"bestmove "<<move_to_uci(selected.best);
        if(ponderEnabled && selected.best) {
            Board child=board;
            Undo undo=child.do_move(selected.best);
            TTEntry ponderEntry{};
            if(tt.probe(child.key,ponderEntry) && ponderEntry.move()) {
                Move ponderMove{}; ponderMove.v=ponderEntry.move();
                const auto legal=generate_legal(child);
                if(std::find(legal.begin(),legal.end(),ponderMove)!=legal.end())
                    std::cout<<" ponder "<<move_to_uci(ponderMove);
            }
            child.undo_move(undo);
        }
        std::cout<<std::endl;
    }
    // Match UCICommand.parse(): String.trim() followed by split(" "). Java trim
    // removes leading/trailing chars <= U+0020; split uses one literal space,
    // preserves interior empty tokens, and drops trailing empty tokens. Tabs
    // and other whitespace inside the command are therefore not separators.
    static std::vector<std::string> split(const std::string& input){
        size_t begin=0,end=input.size();
        while(begin<end && static_cast<unsigned char>(input[begin])<=0x20)++begin;
        while(end>begin && static_cast<unsigned char>(input[end-1])<=0x20)--end;
        const std::string s=input.substr(begin,end-begin);
        std::vector<std::string> v;
        size_t tokenBegin=0;
        for(size_t i=0;i<s.size();++i){
            if(s[i]==' '){v.emplace_back(s.substr(tokenBegin,i-tokenBegin));tokenBegin=i+1;}
        }
        v.emplace_back(s.substr(tokenBegin));
        while(v.size()>1 && v.back().empty())v.pop_back();
        return v;
    }
    void set_position(const std::vector<std::string>& t){
        finish_search();
        const auto startIt=std::find(t.begin(),t.end(),"startpos");
        const auto fenIt=std::find(t.begin(),t.end(),"fen");
        const auto movesIt=std::find(t.begin(),t.end(),"moves");
        if(startIt!=t.end()){
            // Java PositionCommand.parse() gives startpos precedence even if a
            // separate "fen" token is also present in the command.
            board.set_startpos();
        }else if(fenIt!=t.end()){
            const size_t begin=static_cast<size_t>(std::distance(t.begin(),fenIt))+1;
            const size_t end=movesIt==t.end()?t.size():static_cast<size_t>(std::distance(t.begin(),movesIt));
            if(begin>=end){std::cout<<"info string error: missing FEN after fen label"<<std::endl;return;}
            std::string fen;
            for(size_t i=begin;i<end;++i){if(i>begin)fen+=' ';fen+=t[i];}
            Board candidate;
            if(!candidate.set_fen(fen)){std::cout<<"info string error: invalid FEN"<<std::endl;return;}
            board=std::move(candidate);
        }else{
            std::cout<<"info error invalid position command; expecting 'startpos' or 'fen'."<<std::endl;
            board.set_startpos();
        }
        if(movesIt!=t.end()){
            const size_t begin=static_cast<size_t>(std::distance(t.begin(),movesIt))+1;
            for(size_t i=begin;i<t.size();++i){
                const std::string& u=t[i];
                auto moves=generate_legal(board);
                auto it=std::find_if(moves.begin(),moves.end(),[&](Move m){return move_to_uci(m)==u;});
                if(it==moves.end()){std::cout<<"info string illegal move in position: "<<u<<std::endl;break;}
                board.do_move(*it);
            }
        }
    }
    static int parse_int_value(const std::string& value,int fallback){
        if(value.empty())return fallback;
        errno=0;char* end=nullptr;
        const long parsed=std::strtol(value.c_str(),&end,10);
        if(errno==ERANGE||end==value.c_str()||*end!='\0'||parsed<std::numeric_limits<int>::min()||parsed>std::numeric_limits<int>::max())return fallback;
        return static_cast<int>(parsed);
    }
    int parse_int(const std::vector<std::string>& t,size_t& i,int fallback=0){
        if(i+1>=t.size())return fallback;
        return parse_int_value(t[++i],fallback);
    }
    static int parse_int_label(const std::vector<std::string>& t,const std::string& label,int fallback){
        const auto it=std::find(t.begin(),t.end(),label);
        if(it==t.end()||std::next(it)==t.end())return fallback;
        return parse_int_value(*std::next(it),fallback);
    }
    void run_perft_divide(int depth){
        if(depth<1)throw std::invalid_argument("perft depth must be positive");
        auto moves=generate_legal(board);
        uint64_t total=0;
        if(depth==1){
            // Java Perft.perft(board, 1) returns the legal root-move count
            // without populating nodesPerMove, so it emits no divide rows.
            total=moves.size();
        }else{
            std::sort(moves.begin(),moves.end(),[](Move a,Move b){return move_to_uci(a)<move_to_uci(b);});
            for(Move m:moves){
                Undo undo=board.do_move(m);
                const uint64_t count=perft(board,depth-1);
                board.undo_move(undo);
                total+=count;
                std::cout<<move_to_uci(m)<<": "<<count<<std::endl;
            }
        }
        std::cout<<"Nodes searched: "<<total<<std::endl;
    }
    void go(const std::vector<std::string>& t) {
        finish_search();
        const int noValue=std::numeric_limits<int>::min();
        const int perftDepth=parse_int_label(t,"perft",noValue);
        if(perftDepth>0){try{run_perft_divide(perftDepth);}catch(...){std::cout<<"info string invalid perft depth"<<std::endl;}return;}
        SearchLimits lim;
        const int depth=parse_int_label(t,"depth",noValue);
        if(depth>0)lim.depth=std::min(depth,MAX_PLY);
        const int movetime=parse_int_label(t,"movetime",noValue);
        if(movetime>0){lim.softTimeMs=movetime;lim.hardTimeMs=movetime;}
        const int nodes=parse_int_label(t,"nodes",noValue);
        if(nodes>0)lim.nodeLimit=static_cast<uint64_t>(nodes);
        const int wtime=parse_int_label(t,"wtime",noValue);
        const int btime=parse_int_label(t,"btime",noValue);
        const int winc=parse_int_label(t,"winc",noValue);
        const int binc=parse_int_label(t,"binc",noValue);
        const bool hasClocks=wtime>noValue&&btime>noValue;
        // The GUI should only send `go ponder` when the Ponder option is
        // enabled. Be defensive if it does not: treat it as an ordinary
        // clock-managed search so a disabled ponder mode cannot suspend the
        // player's clock indefinitely waiting for ponderhit.
        const bool ponderRequested=std::find(t.begin(),t.end(),"ponder")!=t.end();
        const bool ponderCommand=ponderRequested && ponderEnabled;
        lim.infinite=std::find(t.begin(),t.end(),"infinite")!=t.end();
        const auto searchMovesIt=std::find(t.begin(),t.end(),"searchmoves");
        if(searchMovesIt!=t.end()){
            for(auto it=std::next(searchMovesIt);it!=t.end();++it){
                const auto legal=generate_legal(board);
                const auto moveIt=std::find_if(legal.begin(),legal.end(),[&](Move m){return move_to_uci(m)==*it;});
                if(moveIt!=legal.end())lim.searchMoves.push_back(*moveIt);
            }
        }
        if (lim.hardTimeMs < 0 && hasClocks) {
            // Mirror EngineConfig defaults: TimeFactor=6, IncrementFactor=80,
            // SoftTimeFactor=66, HardTimeFactor=199. Unlike a fixed 1/30 budget,
            // this keeps the native clock allocation aligned with Calvin Java.
            const auto budgets=uci_clock_limits(board.white_to_move,wtime,btime,winc,binc);
            lim.softTimeMs=budgets.first;
            lim.hardTimeMs=budgets.second;
        }
        pondering.store(ponderCommand, std::memory_order_relaxed);
        stop.store(false,std::memory_order_relaxed);
        worker = std::thread([this, lim]() { run_parallel(lim); });
    }
    static std::string trim_copy(std::string value){
        const size_t first=value.find_first_not_of(" \t\r");if(first==std::string::npos)return {};
        const size_t last=value.find_last_not_of(" \t\r");return value.substr(first,last-first+1);
    }
    static std::string duration_iso(int64_t seconds){
        const bool negative=seconds<0;
        uint64_t value=static_cast<uint64_t>(negative?-seconds:seconds);
        const uint64_t hours=value/3600,minutes=(value%3600)/60,secs=value%60;
        const char* sign=negative?"-":"";
        std::ostringstream out;
        out<<"PT";
        if(hours)out<<sign<<hours<<'H';
        if(minutes)out<<sign<<minutes<<'M';
        if(secs||(!hours&&!minutes))out<<sign<<secs<<'S';
        return out.str();
    }
    static void log_scoredata_start(const std::string& inputPath,const std::string& outputPath,
                                    int softNodes,int hardNodes,int resume,bool pretty){
        if(pretty){
            std::cout<<"\n\x1b[34mBeginning Data Scoring\x1b[0m\n"
                     <<"Input File    : \x1b[32m"<<inputPath<<"\x1b[0m\n"
                     <<"Output File   : \x1b[32m"<<outputPath<<"\x1b[0m\n"
                     <<"Soft Limit    : \x1b[31m"<<softNodes<<"\x1b[0m\n"
                     <<"Hard Limit    : \x1b[31m"<<hardNodes<<"\x1b[0m\n"
                     <<"Resume Offset : \x1b[31m"<<resume<<"\x1b[0m\n";
        }else{
            std::cout<<"Scoring training data from "<<inputPath<<" to "<<outputPath
                     <<", soft limit "<<softNodes<<", hard limit "<<hardNodes
                     <<", resume offset "<<resume<<'\n';
        }
    }
    static void log_scoredata_progress(std::chrono::steady_clock::time_point start,
                                       int resume,uint64_t scored,uint64_t excluded,bool pretty){
        const auto elapsed=std::chrono::duration_cast<std::chrono::seconds>(
            std::chrono::steady_clock::now()-start).count();
        const int64_t total=static_cast<int64_t>(scored+excluded)+resume;
        const int64_t sinceResume=total-resume;
        const int64_t remaining=100000000-total;
        const double rate=elapsed>0?static_cast<double>(sinceResume)/static_cast<double>(elapsed):
                          (sinceResume==0?std::numeric_limits<double>::quiet_NaN():
                                          std::numeric_limits<double>::infinity());
        std::ostringstream rateText;
        if(std::isnan(rate))rateText<<"NaN";
        else if(std::isinf(rate))rateText<<"Infinity";
        else rateText<<std::fixed<<std::setprecision(0)<<rate;
        const int64_t estimate=(std::isfinite(rate)&&rate>0)?static_cast<int64_t>(remaining/rate):0;
        const std::string elapsedText=duration_iso(elapsed),estimateText=duration_iso(estimate);
        if(pretty){
            std::cout<<"total \x1b[36m"<<total<<"\x1b[0m, since resume \x1b[36m"<<sinceResume
                     <<"\x1b[0m, scored \x1b[36m"<<scored<<"\x1b[0m, excluded \x1b[36m"<<excluded
                     <<"\x1b[0m, time \x1b[36m"<<elapsedText<<"\x1b[0m, pos/s \x1b[36m"<<rateText.str()
                     <<"\x1b[0m, remaining pos \x1b[36m"<<remaining<<"\x1b[0m remaining time \x1b[36m"
                     <<estimateText<<"\x1b[0m\n";
        }else{
            std::cout<<"total "<<total<<", since resume "<<sinceResume<<", scored "<<scored
                     <<", excluded "<<excluded<<", time "<<elapsedText<<", pos/s "<<rateText.str()
                     <<", remaining pos "<<remaining<<" remaining time "<<estimateText<<'\n';
        }
    }
    static std::string score_training_line(TrainingWorker& worker,const std::string& line,int softNodes,int hardNodes,
                                           const std::atomic<bool>& cancelled){
        if(cancelled.load(std::memory_order_relaxed))return {};
        const size_t a=line.find('|');const size_t b=a==std::string::npos?a:line.find('|',a+1);
        if(a==std::string::npos||b==std::string::npos)throw std::runtime_error("malformed training-data row");
        const std::string fen=trim_copy(line.substr(0,a));
        const int originalScore=std::stoi(trim_copy(line.substr(a+1,b-a-1)));
        const std::string result=trim_copy(line.substr(b+1));
        const bool badOriginal=std::abs(originalScore)>=10000
            ||(originalScore>=1000&&lower_ascii(result)=="0.0")
            ||(originalScore<=-1000&&lower_ascii(result)=="1.0");
        if(badOriginal)return {};
        if(!worker.board.set_fen(fen))throw std::runtime_error("invalid FEN in training-data row");
        if(worker.board.in_check())return {};
        if(cancelled.load(std::memory_order_relaxed))return {};
        worker.stop.store(false,std::memory_order_relaxed);
        if(cancelled.load(std::memory_order_relaxed))worker.stop.store(true,std::memory_order_relaxed);
        worker.pondering.store(false,std::memory_order_relaxed);
        SearchLimits limits;limits.softTimeMs=30000;limits.hardTimeMs=30000;
        limits.nodeLimit=static_cast<uint64_t>(std::max(1,softNodes));
        limits.hardNodeLimit=static_cast<uint64_t>(std::max(1,hardNodes));
        NativeSearchResult searched;
        try{searched=worker.searcher->run(limits,true,std::chrono::steady_clock::now());}
        catch(const std::exception& e){
            std::lock_guard<std::mutex> lock(output_mutex());
            std::cout<<"info error scoring fen "<<fen<<" "<<e.what()<<std::endl;
            return {};
        }
        if(cancelled.load(std::memory_order_relaxed)||!searched.best)return {};
        if(worker.board.sq[searched.best.to()]!=0)return {};
        int score=searched.score;
        if(score_is_mate(score)||std::abs(score)>=10000)return {};
        const bool badResult=(score>=1000&&lower_ascii(result)=="0.0")
            ||(score<=-1000&&lower_ascii(result)=="1.0");
        if(badResult)return {};
        if(!worker.board.white_to_move)score=-score;
        return fen+" | "+std::to_string(score)+" | "+result;
    }
    void run_scoredata(const std::vector<std::string>& args){
        std::string inputPath,outputPath;int softNodes=5000,hardNodes=100000,resume=0;
        for(size_t i=1;i+1<args.size();++i){
            if(args[i]=="input")inputPath=args[++i];
            else if(args[i]=="output")outputPath=args[++i];
            else if(args[i]=="soft"){try{softNodes=std::stoi(args[++i]);}catch(...){}}
            else if(args[i]=="hard"){try{hardNodes=std::stoi(args[++i]);}catch(...){}}
            else if(args[i]=="resume"){try{resume=std::stoi(args[++i]);}catch(...){}}
        }
        if(inputPath.empty()||outputPath.empty()){std::cout<<"info error scoredata requires input and output paths"<<std::endl;return;}
        std::ifstream input(inputPath);if(!input){std::cout<<"info error input file "<<inputPath<<" does not exist"<<std::endl;return;}
        std::ofstream output(outputPath,std::ios::app);if(!output){std::cout<<"info error cannot open output file "<<outputPath<<std::endl;return;}
        const bool pretty=UCI_PRETTY_ENABLED.load(std::memory_order_relaxed);
        log_scoredata_start(inputPath,outputPath,softNodes,hardNodes,resume,pretty);
        constexpr size_t THREAD_COUNT=20,BATCH_SIZE=THREAD_COUNT*500;
        std::vector<int> savedTunables;savedTunables.reserve(NATIVE_TUNABLES.size());
        for(auto& tunable:NATIVE_TUNABLES){savedTunables.push_back(tunable.value);tunable.value=tunable.defaultValue;}
        auto restoreTunables=[&](){for(size_t i=0;i<NATIVE_TUNABLES.size();++i)NATIVE_TUNABLES[i].value=savedTunables[i];};
        std::vector<std::unique_ptr<TrainingWorker>> workers;workers.reserve(THREAD_COUNT);
        for(size_t i=0;i<THREAD_COUNT;++i)workers.push_back(std::make_unique<TrainingWorker>());
        const bool previousOutput=UCI_OUTPUT_ENABLED.exchange(false,std::memory_order_relaxed);
        std::vector<std::string> batch;batch.reserve(BATCH_SIZE);std::string line;
        uint64_t count=0,scored=0,excluded=0;
        const auto start=std::chrono::steady_clock::now();
        auto processBatch=[&](){
            std::vector<std::vector<std::string>> partitions(THREAD_COUNT);
            const size_t partitionSize=batch.size()/THREAD_COUNT;
            std::vector<std::thread> tasks;tasks.reserve(THREAD_COUNT);
            std::vector<std::future<void>> futures;futures.reserve(THREAD_COUNT);
            std::atomic<bool> cancelled{false};
            for(size_t i=0;i<THREAD_COUNT;++i){
                const size_t begin=i*partitionSize,end=(i+1==THREAD_COUNT)?batch.size():(i+1)*partitionSize;
                std::packaged_task<void()> task([&,i,begin,end]{
                    try{
                        for(size_t j=begin;j<end&&!cancelled.load(std::memory_order_relaxed);++j){
                            std::string row=score_training_line(*workers[i],batch[j],softNodes,hardNodes,cancelled);
                            if(!row.empty())partitions[i].push_back(std::move(row));
                        }
                    }catch(const std::exception& e){
                        throw std::runtime_error("Failed to score partition "+std::to_string(i)+": "+e.what());
                    }
                });
                futures.push_back(task.get_future());
                tasks.emplace_back(std::move(task));
            }
            auto stopWorkers=[&](){cancelled.store(true,std::memory_order_relaxed);for(auto& worker:workers)worker->stop.store(true,std::memory_order_relaxed);};
            auto joinTasks=[&](){for(auto& task:tasks)if(task.joinable())task.join();};
            try{
                for(auto& future:futures){
                    if(future.wait_for(std::chrono::seconds(CALVIN_SCOREDATA_TIMEOUT_SECONDS))!=std::future_status::ready){
                        stopWorkers();joinTasks();throw std::runtime_error("Failed to score batch: worker future timed out after "+std::to_string(CALVIN_SCOREDATA_TIMEOUT_SECONDS)+" seconds");
                    }
                    try{future.get();}
                    catch(const std::exception& e){stopWorkers();joinTasks();throw std::runtime_error(std::string("Failed to score batch: ")+e.what());}
                }
            }catch(...){stopWorkers();joinTasks();throw;}
            joinTasks();
            size_t kept=0;for(const auto& part:partitions)kept+=part.size();
            for(const auto& part:partitions)for(const auto& row:part)output<<row<<'\n';
            output.flush();if(!output)throw std::runtime_error("Failed to write output file");
            scored+=kept;excluded+=batch.size()-kept;
            for(auto& worker:workers)worker->searcher->clear_history();
            batch.clear();
        };
        try{
            while(std::getline(input,line)){
                if(count++<static_cast<uint64_t>(std::max(0,resume)))continue;
                if(scored>0&&batch.empty())log_scoredata_progress(start,resume,scored,excluded,pretty);
                batch.push_back(line);
                if(batch.size()==BATCH_SIZE)processBatch();
            }
            // Java deliberately leaves a trailing partial batch unprocessed.
        }catch(const std::exception& e){restoreTunables();UCI_OUTPUT_ENABLED.store(previousOutput,std::memory_order_relaxed);std::cout<<"info error "<<e.what()<<std::endl;return;}
        restoreTunables();
        UCI_OUTPUT_ENABLED.store(previousOutput,std::memory_order_relaxed);
        std::cout<<"info string score data complete"<<std::endl;
    }
    void set_option(const std::vector<std::string>& t){
        auto get_after=[&](const std::string& label)->std::optional<std::string>{
            const auto it=std::find(t.begin(),t.end(),label);
            if(it==t.end()||std::next(it)==t.end())return std::nullopt;
            return *std::next(it);
        };
        const auto nameValue=get_after("name");
        if(!nameValue||nameValue->empty()){
            std::cout<<"info error missing required option name"<<std::endl;return;
        }
        const std::string& name=*nameValue;
        const auto valueValue=get_after("value");
        if(name=="Hash"||name=="Threads"){
            if(!valueValue){std::cout<<"info error missing required option value"<<std::endl;return;}
            size_t used=0;int n=0;
            try{n=std::stoi(*valueValue,&used);if(used!=valueValue->size())throw std::invalid_argument("trailing characters");}
            catch(...){std::cout<<"info error invalid value for option "<<name<<": "<<*valueValue<<std::endl;return;}
            if(name=="Hash"){
                if(n<1||n>1024){std::cout<<"hash size "<<n<<" not in valid range 1 - 1024"<<std::endl;return;}
                hashMb=n;tt.resize(hashMb);rebuild_searchers();std::cout<<"info string Hash "<<hashMb<<std::endl;
            }else{
                if(n<1||n>512){std::cout<<"thread count "<<n<<" not in valid range 1 - 512"<<std::endl;return;}
                threads=n;rebuild_searchers();std::cout<<"info string Threads "<<threads<<std::endl;
            }
            return;
        }
        if(name=="Ponder"||name=="Pretty"||name=="UCI_Chess960"){
            if(!valueValue){std::cout<<"info error missing required option value"<<std::endl;return;}
            const bool enabled=lower_ascii(*valueValue)=="true";
            if(name=="Ponder"){ponderEnabled=enabled;std::cout<<"info string Ponder "<<(enabled?"true":"false")<<std::endl;}
            else if(name=="Pretty"){prettyEnabled=enabled;UCI_PRETTY_ENABLED.store(enabled,std::memory_order_relaxed);std::cout<<"info string Pretty "<<(enabled?"true":"false")<<std::endl;}
            else{UCI_CHESS960=enabled;std::cout<<"info string UCI_Chess960 "<<(enabled?"true":"false")<<std::endl;}
            return;
        }
        if(!valueValue){
            std::cout<<"info error missing required option value"<<std::endl;return;
        }
        size_t used=0;int n=0;
        try{n=std::stoi(*valueValue,&used);if(used!=valueValue->size())throw std::invalid_argument("trailing characters");}
        catch(...){std::cout<<"info error missing required option value"<<std::endl;return;}
        if(n==-1){std::cout<<"info error missing required option value"<<std::endl;return;}
        if(auto* tunable=find_tunable(name)){
            if(n<tunable->min||n>tunable->max)
                std::cout<<"info error value "<<n<<" is out of range for option "<<name<<std::endl;
            tunable->value=n;
            std::cout<<"info string "<<name<<" "<<n<<std::endl;
            return;
        }
        std::cout<<"info error no option found with name "<<name<<std::endl;
    }
    bool verify_uci_parser(std::string& reason){
        const int missing=std::numeric_limits<int>::min();
        const std::vector<std::string> malformed={"go","depth","12abc"};
        const std::vector<std::string> signedValue={"go","depth","+12"};
        const std::vector<std::string> zeroPerft={"go","perft","0"};
        const std::vector<std::string> positivePerft={"go","perft","2"};
        const std::vector<std::string> independent={"go","depth","wtime","1500","btime","1000"};
        if(parse_int_label(malformed,"depth",missing)!=missing){reason="numeric-prefix parsing was accepted";return false;}
        if(parse_int_label(signedValue,"depth",missing)!=12){reason="signed Integer.parseInt value was rejected";return false;}
        if(parse_int_label(zeroPerft,"perft",missing)>0){reason="zero perft incorrectly activates perft mode";return false;}
        if(parse_int_label(positivePerft,"perft",missing)!=2){reason="positive perft depth was not parsed";return false;}
        if(parse_int_label(independent,"depth",missing)!=missing
           ||parse_int_label(independent,"wtime",missing)!=1500
           ||parse_int_label(independent,"btime",missing)!=1000){reason="one malformed/missing field interfered with another label lookup";return false;}
        const auto repeatedSpace=split("  IsReady  ");
        if(repeatedSpace.size()!=1 || repeatedSpace[0]!="IsReady"){reason="Java trim semantics for leading/trailing spaces differ";return false;}
        const auto interiorEmpty=split("go  depth 12");
        if(interiorEmpty.size()!=4 || interiorEmpty[0]!="go" || !interiorEmpty[1].empty() || interiorEmpty[2]!="depth" || interiorEmpty[3]!="12"){reason="literal-space split did not preserve interior empty tokens";return false;}
        const auto emptyValue=split("go depth  12");
        if(emptyValue.size()!=4 || emptyValue[2]!="" || emptyValue[3]!="12"){reason="empty argument token was not preserved";return false;}
        const auto embeddedTab=split("go\tdepth 12");
        if(embeddedTab.size()!=2 || embeddedTab[0]!="go\tdepth" || embeddedTab[1]!="12"){reason="embedded tab was incorrectly treated as a separator";return false;}
        const auto trimmedTab=split("\tisready\t");
        if(trimmedTab.size()!=1 || trimmedTab[0]!="isready"){reason="Java trim control-character behavior differs";return false;}
        const auto allTrim=split(" \t\r\n ");
        if(allTrim.size()!=1 || !allTrim[0].empty()){reason="empty trimmed input token differs from Java split";return false;}
        reason="Java literal-space split, trim semantics, interior empty tokens, tab handling and strict signed-integer parsing";
        return true;
    }
    void print_display(){
        for(int rank=7;rank>=0;--rank){std::cout<<" +---+---+---+---+---+---+---+---+\n";for(int file=0;file<8;++file){int pc=board.sq[square(file,rank)];char c=' ';if(pc){static const char letters[]=" PNBRQK";c=letters[type_of(pc)+1];if(colour_of(pc)==BLACK)c=static_cast<char>(std::tolower(static_cast<unsigned char>(c)));}std::cout<<" | "<<c;}std::cout<<" | "<<(rank+1)<<"\n";}
        std::cout<<" +---+---+---+---+---+---+---+---+\n   a   b   c   d   e   f   g   h\n\n"<<(board.white_to_move?"White":"Black")<<" to move\n";
    }
    void print_threats(){
        const int side=board.white_to_move?BLACK:WHITE;uint64_t mask=0;
        for(int sqr=0;sqr<64;++sqr)if(board.attacked(sqr,side))mask|=1ULL<<sqr;
        for(int rank=7;rank>=0;--rank){std::cout<<" +---+---+---+---+---+---+---+---+\n";for(int file=0;file<8;++file)std::cout<<" | "<<((mask&(1ULL<<square(file,rank)))?'1':' ');std::cout<<" | "<<(rank+1)<<"\n";}
        std::cout<<" +---+---+---+---+---+---+---+---+\n   a   b   c   d   e   f   g   h\n\n";
    }
    void print_params(){
        std::vector<const NativeTunable*> sorted;for(const auto& t:NATIVE_TUNABLES)sorted.push_back(&t);
        std::sort(sorted.begin(),sorted.end(),[](auto a,auto b){return std::string(a->name)<b->name;});
        for(const auto* t:sorted){double step=std::max(0.5,std::round((t->max-t->min)/20.0));std::cout<<t->name<<", int, "<<t->value<<", "<<t->min<<", "<<t->max<<", "<<std::fixed<<std::setprecision(1)<<step<<", 0.002"<<std::defaultfloat<<std::endl;}
    }

    void print_tunable_diagnostics(){
        for(const auto& t:NATIVE_TUNABLES)
            std::cout<<"TUNABLE\t"<<t.name<<"\t"<<t.value<<"\t"<<t.min<<"\t"<<t.max<<"\t"<<t.step<<std::endl;
        for(const auto& t:NATIVE_TUNABLES){
            const double spsaStep=std::max(0.5,std::round((t.max-t.min)/20.0));
            std::cout<<"SPSA\t"<<t.name<<", int, "<<t.value<<", "<<t.min<<", "<<t.max<<", "
                     <<std::fixed<<std::setprecision(1)<<spsaStep<<", 0.002"<<std::defaultfloat<<std::endl;
        }
        for(int piece=0;piece<6;++piece)
            std::cout<<"SEE\t"<<piece<<"\t"<<see_value(piece)<<std::endl;
        for(int capture=0;capture<2;++capture)
            for(int depth=1;depth<MAX_PLY;++depth)
                for(int moveCount=1;moveCount<250;++moveCount)
                    std::cout<<"LMR\t"<<capture<<"\t"<<depth<<"\t"<<moveCount<<"\t"
                             <<lmr_table_reduction(capture!=0,depth,moveCount)<<std::endl;
    }

    void print_help(){
        std::cout<<"\n"
                 <<"the following commands are available:\n"
                 <<"uci            -- print engine info\n"
                 <<"isready        -- check if engine is ready\n"
                 <<"setoption      -- set engine options (type 'uci' to see the available options'\n"
                 <<"                   args:\n"
                 <<"                       -- name: the name of the option to change\n"
                 <<"                       -- value: the new value for the option\n"
                 <<"ucinewgame     -- clear the board and set up a new game\n"
                 <<"position       -- set up the board position\n"
                 <<"                   args:\n"
                 <<"                       -- startpos: set up the starting position\n"
                 <<"                          OR\n"
                 <<"                       -- fen: supply the position in FEN string format\n"
                 <<"                       -- moves: the moves played from the supplied position\n"
                 <<"go             -- start searching for the best move\n"
                 <<"                   args:\n"
                 <<"                       -- movetime: the time to spend searching in milliseconds\n"
                 <<"                          OR\n"
                 <<"                       -- wtime: white time remaining in milliseconds\n"
                 <<"                       -- btime: black time remaining in milliseconds\n"
                 <<"                       -- winc: white increment in milliseconds\n"
                 <<"                       -- binc: black increment in milliseconds\n"
                 <<"                       -- nodes: max nodes to search\n"
                 <<"                       -- depth: max depth to search\n"
                 <<"                          OR \n"
                 <<"                       -- perft <depth>: run a perft test to the specified depth\n"
                 <<"stop           -- stop searching and return the best move\n"
                 <<"display / d    -- display the current board state\n"
                 <<"fen            -- print the FEN string for the current position\n"
                 <<"eval           -- evaluate the current position\n"
                 <<"pretty         -- toggle pretty console output\n"
                 <<"scoredata      -- score a data file with the engine, to train a neural network\n"
                 <<"                   args:\n"
                 <<"                       -- input: the input file to score\n"
                 <<"                       -- output: the output file to write the scores to\n"
                 <<"                       -- depth: the depth to search to (default 5000)\n"
                 <<"                       -- resume: the line number to resume from (default 0)\n"
                 <<"quit           -- exit the application\n\n";
    }
    void command_impl(const std::string& line){auto t=split(line);if(t.empty())return;const std::string originalCommand=t[0];const std::string c=lower_ascii(originalCommand);
        if(c=="uci"){std::cout<<"id name Calvin 6.1.1"<<std::endl;std::cout<<"id author Dan Kelsey"<<std::endl;std::cout<<"option name Hash type spin default 16 min 1 max 1024"<<std::endl;std::cout<<"option name Threads type spin default 1 min 1 max 512"<<std::endl;std::cout<<"option name Ponder type check default false"<<std::endl;std::cout<<"option name UCI_Chess960 type check default false"<<std::endl;std::cout<<"option name Pretty type check default false"<<std::endl;std::vector<const NativeTunable*> sorted;for(const auto& tunable:NATIVE_TUNABLES)sorted.push_back(&tunable);std::sort(sorted.begin(),sorted.end(),[](auto a,auto b){return std::string(a->name)<b->name;});for(const auto* tunable:sorted)std::cout<<"option name "<<tunable->name<<" type spin default "<<tunable->value<<" min "<<tunable->min<<" max "<<tunable->max<<std::endl;prettyEnabled=false;UCI_PRETTY_ENABLED.store(false,std::memory_order_relaxed);std::cout<<"uciok"<<std::endl;}
        else if(c=="isready")std::cout<<"readyok"<<std::endl;
        else if(c=="help")print_help();
        else if(c=="ucinewgame"){reset_new_game();}
        else if(c=="position")set_position(t);
        else if(c=="go")go(t);
        else if(c=="stop"){
            // Java UCI.handleStop() is non-blocking: clear pondering and signal
            // cancellation, but let the search future finish asynchronously.
            // Commands that mutate board/searcher state and quit still join via
            // finish_search() before touching shared search state.
            pondering.store(false,std::memory_order_relaxed);
            stop.store(true,std::memory_order_release);
        }
        else if(c=="ponderhit")pondering.store(false,std::memory_order_relaxed);
        else if(c=="setoption") {finish_search();set_option(t);}
        else if(c=="quit"){finish_search();quit=true;}
        else if(c=="dont"){
            std::string joined;for(size_t i=0;i<t.size();++i){if(i)joined+=' ';joined+=t[i];}
            if(joined=="Dont miss the ShredderChess Annual Barbeque")std::cout<<"info string just tell me the date and time..."<<std::endl;
            else std::cout<<"info error unknown command "<<originalCommand<<std::endl;
        }
        else if(c=="perft"&&t.size()>1){finish_search();try{run_perft_divide(std::stoi(t[1]));}catch(...){std::cout<<"info string invalid perft depth"<<std::endl;}}
        else if(c=="d"||c=="display"){finish_search();print_display();}
        else if(c=="fen"){finish_search();std::cout<<board.fen_for_uci()<<std::endl;}
        else if(c=="pgn"){
            finish_search();
            try { std::cout << board_to_pgn(board) << std::endl; }
            catch(const std::exception& e) { std::cout << "info string PGN error: " << e.what() << std::endl; }
        }
        else if(c=="san"){
            finish_search();
            const auto legal=generate_legal(board);
            if(t.size()>1){
                auto it=std::find_if(legal.begin(),legal.end(),[&](Move m){return move_to_uci(m)==t[1];});
                if(it==legal.end()) std::cout<<"info string SAN error: illegal move "<<t[1]<<std::endl;
                else std::cout<<move_to_san(board,*it)<<std::endl;
            } else {
                std::cout<<"SAN_BEGIN"<<std::endl;
                for(const Move move:legal) std::cout<<move_to_uci(move)<<" "<<move_to_san(board,move)<<std::endl;
                std::cout<<"SAN_END"<<std::endl;
            }
        }
        else if(c=="threats"){finish_search();print_threats();}
        else if(c=="params"){finish_search();print_params();}
        else if(c=="verify-tunables"){finish_search();print_tunable_diagnostics();}
        else if(c=="verify-uci-parser"){std::string reason;const bool ok=verify_uci_parser(reason);std::cout<<"info string UCI parser verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
#ifdef CALVIN_TESTING
        else if(c=="verify-command-exception"){throw std::runtime_error("test command exception");}
#endif
        else if(c=="hashfull"){finish_search();std::cout<<std::fixed<<std::setprecision(1)<<tt.fill_permille()/10.0<<std::endl;} 
        else if(c=="pretty"){prettyEnabled=!prettyEnabled;UCI_PRETTY_ENABLED.store(prettyEnabled,std::memory_order_relaxed);std::cout<<"info string Pretty "<<(prettyEnabled?"true":"false")<<std::endl;}
        else if(c=="verify-pretty"){
            finish_search();
            const std::vector<Move> pv1={Move(12,28),Move(52,36),Move(6,21)};
            const std::vector<Move> pv2={Move(11,27),Move(51,35)};
            const std::vector<Move> emptyPv{};
            std::cout<<Searcher::pretty_search_line(12,20,123,9876,1234567,654321,123.4f,pv1)<<std::endl;
            std::cout<<Searcher::pretty_search_line(3,7,-45,8,999,9999,1000.0f,pv2)<<std::endl;
            std::cout<<Searcher::pretty_search_line(1,1,0,0,0,0,0.0f,emptyPv)<<std::endl;
            std::cout<<Searcher::pretty_search_line(18,27,MATE-7,15000,987654321,123456789,999.9f,pv1)<<std::endl;
            std::cout<<Searcher::pretty_search_line(18,30,-(MATE-9),150001,1000000000,999999999,0.1f,pv2)<<std::endl;
        }
        else if(c=="verify-pretty-banner"){
            finish_search();
            std::cout<<"PRETTY_BANNER_BEGIN"<<std::endl<<Searcher::pretty_banner()<<"PRETTY_BANNER_END"<<std::endl;
        }
        else if(c=="verify-pretty-engine-info"){
            finish_search();
            std::cout<<"PRETTY_ENGINE_INFO_BEGIN"<<std::endl;
            Searcher::print_engine_info(true);
            std::cout<<"PRETTY_ENGINE_INFO_END"<<std::endl;
        }
        else if(c=="bench"){finish_search();run_bench_once(true);}
        else if(c=="eval"){finish_search();Accumulator a;rebuild_accumulator(board,a);std::cout<<evaluate(board,a)<<std::endl;}
        else if(c=="verify-newgame"){std::string reason;bool ok=verify_newgame_tt_reset(reason);std::cout<<"info string new-game TT reset verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verifyfused"){finish_search();std::string reason;bool ok=verify_fused_accumulator_updates(reason);std::cout<<"info string NNUE fused accumulator verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verify-feature-batch"){finish_search();std::string reason;bool ok=verify_nnue_feature_batch(reason);std::cout<<"info string NNUE feature-batch verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verifyaccum"){finish_search();std::string reason;bool ok=verify_accumulator_updates(reason);std::cout<<"info string NNUE accumulator verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verifyaccum-sequences"){finish_search();std::string reason;bool ok=verify_accumulator_sequences(reason);std::cout<<"info string NNUE accumulator sequence verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verifyaccum-moves"){finish_search();std::string reason;bool ok=verify_move_generated_accumulator_updates(reason);std::cout<<"info string NNUE move-generated update verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verifykingrefresh"){finish_search();std::string reason;bool ok=verify_king_bucket_move_refresh(reason);std::cout<<"info string NNUE king bucket/mirror refresh verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verifyaccum-layout"){finish_search();std::string reason;bool ok=verify_nnue_accumulator_layout(reason);std::cout<<"info string NNUE accumulator layout verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verifyweight-layout" || c=="verifyfeature-row-layout"){finish_search();std::string reason;bool ok=verify_nnue_weight_layout(reason);std::cout<<"info string NNUE feature-row layout verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verify-nnue-forward"){finish_search();std::string reason;bool ok=verify_nnue_forward_kernel(reason);std::cout<<"info string NNUE forward-kernel verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verifybucketcache"){finish_search();std::string reason;bool ok=verify_input_bucket_cache(reason);std::cout<<"info string NNUE input bucket cache verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verifynull"){finish_search();std::string reason;bool ok=verify_null_move_semantics(reason);std::cout<<"info string null-move verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verifydraw"){finish_search();std::string reason;bool ok=verify_repetition_semantics(reason);std::cout<<"info string repetition verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verify960"){finish_search();std::string reason;bool ok=verify_chess960(reason);std::cout<<"info string Chess960 verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verify-movepicker"){finish_search();Board testBoard=board;Searcher verifier(testBoard,tt,stop,pondering);std::string reason;bool ok=verifier.verify_move_picker(reason);std::cout<<"info string MovePicker verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verify-movebuffer"){finish_search();std::string reason;bool ok=verify_fixed_move_buffer(reason);std::cout<<"info string Fixed move-buffer verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verify-tt-stripes"){finish_search();std::string reason;bool ok=tt.verify_concurrent_stripes(reason);std::cout<<"info string TT stripe verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verify-tt-lifecycle"){finish_search();std::string reason;bool ok=tt.verify_concurrent_lifecycle(reason);std::cout<<"info string TT lifecycle verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verify-history-isolation"){finish_search();std::string reason;bool ok=verify_searcher_cacheline_isolation(reason);std::cout<<"info string Search history isolation verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verify-movegen"){finish_search();std::string reason;bool ok=verify_magic_slider_tables(reason);std::cout<<"info string MoveGenerator verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verifyattacks"){finish_search();std::string reason;bool ok=verify_bitboard_attacks(reason);std::cout<<"info string Bitboard attack verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verifyboard"){finish_search();std::string reason;bool ok=verify_board_bitboards(reason);std::cout<<"info string Board bitboard verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verifyhashincremental"){finish_search();std::string reason;bool ok=verify_incremental_hashes(reason);std::cout<<"info string Incremental Zobrist verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
#ifdef CALVIN_SEARCH_DEBUG
        else if(c=="hashkeys"){
            finish_search();
            std::cout<<"HASH "
                     <<std::hex<<std::setfill('0')<<std::setw(16)<<board.key<<" "
                     <<std::setw(16)<<board.pawn_key<<" "
                     <<std::setw(16)<<board.non_pawn_keys[WHITE]<<" "
                     <<std::setw(16)<<board.non_pawn_keys[BLACK]
                     <<std::dec<<std::setfill(' ')<<std::endl;
        }
        else if(c=="featuremap"){
            finish_search();
            for(int piece=PAWN;piece<=KING;++piece)
                for(int sq=0;sq<64;++sq)
                    for(int pieceColour=WHITE;pieceColour<=BLACK;++pieceColour)
                        for(int perspective=WHITE;perspective<=BLACK;++perspective)
                            for(int mirror=0;mirror<=1;++mirror)
                                std::cout<<"FEATURE "<<piece<<" "<<sq<<" "<<pieceColour<<" "<<perspective<<" "<<mirror<<" "
                                         <<feature_index(piece,sq,pieceColour,perspective,mirror)<<std::endl;
        }
        else if(c=="kingstate"){
            finish_search();
            for(int perspective=WHITE;perspective<=BLACK;++perspective)
                for(int king=0;king<64;++king){
                    const bool mirror=nnue_king_mirror(king);
                    const int oriented=perspective==WHITE?king:flip_rank(king);
                    std::cout<<"KINGSTATE "<<perspective<<" "<<king<<" "<<oriented<<" "
                             <<nnue_king_bucket(king,perspective)<<" "<<static_cast<int>(mirror)<<std::endl;
                }
        }
        else if(c=="kingtransitions"){
            finish_search();
            for(int perspective=WHITE;perspective<=BLACK;++perspective)
                for(int from=0;from<64;++from)
                    for(int to=0;to<64;++to){
                        const bool oldMirror=nnue_king_mirror(from),newMirror=nnue_king_mirror(to);
                        const int oldBucket=nnue_king_bucket(from,perspective),newBucket=nnue_king_bucket(to,perspective);
                        const bool refresh=nnue_king_refresh_required(from,to,perspective);
                        std::cout<<"KINGTRANS "<<perspective<<" "<<from<<" "<<to<<" "
                                 <<oldBucket<<" "<<newBucket<<" "<<static_cast<int>(oldMirror)<<" "
                                 <<static_cast<int>(newMirror)<<" "<<static_cast<int>(refresh)<<std::endl;
                    }
        }
        else if(c=="verify-see"){
            finish_search();
            std::cout<<"SEE_BEGIN"<<std::endl;
            const auto moves=generate_legal(board);
            for(const Move move:moves){
                int lo=-8192,hi=8192;
                while(lo<hi){const int mid=lo+(hi-lo+1)/2;if(see_ge(board,move,mid))lo=mid;else hi=mid-1;}
                std::cout<<"SEEVALUE "<<move_to_uci(move)<<" "<<lo<<std::endl;
            }
            std::cout<<"SEE_END"<<std::endl;
        }
#endif
        else if(c=="scoredata"){finish_search();run_scoredata(t);}
        else std::cout<<"info error unknown command "<<originalCommand<<std::endl;
    }
    bool verify_newgame_tt_reset(std::string& reason){
        // Exercise the same reset path used by the UCI ucinewgame command.
        constexpr uint64_t marker=0x6A09E667F3BCC909ULL;
        tt.clear();
        tt.store(marker,Move(0,1),123,45,5,BOUND_EXACT,0,false);
        TTEntry entry{};
        if(!tt.probe(marker,entry)){
            reason="test entry was not readable before new-game reset";
            return false;
        }
        reset_new_game();
        if(tt.probe(marker,entry)){
            reason="shared transposition-table entry survived ucinewgame reset";
            return false;
        }
        if(board.fen()!="rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1"){
            reason="ucinewgame did not restore the standard starting position";
            return false;
        }
        reason="ucinewgame clears shared TT and worker histories and resets the board";
        return true;
    }
public:
    static bool self_test_uci_clock_parser(std::string& reason) {
        const int missing=std::numeric_limits<int>::min();
        const std::vector<std::string> normal={"go","wtime","1500","btime","1000","winc","25","binc","10"};
        if(parse_int_label(normal,"wtime",missing)!=1500
           ||parse_int_label(normal,"btime",missing)!=1000
           ||parse_int_label(normal,"winc",missing)!=25
           ||parse_int_label(normal,"binc",missing)!=10){
            reason="valid clock and increment fields were not parsed independently";return false;
        }
        const std::vector<std::string> missingIncrement={"go","wtime","1500","btime","1000","winc"};
        if(parse_int_label(missingIncrement,"winc",missing)!=missing
           ||parse_int_label(missingIncrement,"binc",missing)!=missing){
            reason="missing increment fields did not retain the missing-value sentinel";return false;
        }
        const std::vector<std::string> malformedClock={"go","wtime","1500ms","btime","1000"};
        if(parse_int_label(malformedClock,"wtime",missing)!=missing
           ||parse_int_label(malformedClock,"btime",missing)!=1000){
            reason="malformed clock value was accepted or contaminated the other clock";return false;
        }
        const std::vector<std::string> overflowClock={"go","wtime","2147483648","btime","1000"};
        const std::vector<std::string> underflowIncrement={"go","wtime","1500","btime","1000","winc","-2147483649"};
        if(parse_int_label(overflowClock,"wtime",missing)!=missing
           ||parse_int_label(underflowIncrement,"winc",missing)!=missing){
            reason="out-of-range clock or increment value was accepted";return false;
        }
        const std::vector<std::string> signedClock={"go","wtime","-25","btime","0","winc","+7","binc","-3"};
        if(parse_int_label(signedClock,"wtime",missing)!=-25
           ||parse_int_label(signedClock,"btime",missing)!=0
           ||parse_int_label(signedClock,"winc",missing)!=7
           ||parse_int_label(signedClock,"binc",missing)!=-3){
            reason="strict signed integer clock parsing changed";return false;
        }
        const auto fallback=uci_clock_limits(true,-25,0,-3,-3);
        if(fallback.first!=39||fallback.second!=119){
            reason="negative/zero remaining time or increment fallback changed unexpectedly";return false;
        }
        reason="valid, missing, malformed, overflow, signed, zero and negative UCI clock fields passed";
        return true;
    }
    UCIEngine() : prettyEnabled(Searcher::standard_streams_are_terminal()) {
        UCI_PRETTY_ENABLED.store(prettyEnabled,std::memory_order_relaxed);
        tt.resize(hashMb);
        rebuild_searchers();
        Searcher::print_engine_info(prettyEnabled);
    }
    void run_bench_once(bool printResult){
        finish_search();
        if(threads!=1){threads=1;rebuild_searchers();}
        const bool previous=UCI_OUTPUT_ENABLED.exchange(false,std::memory_order_relaxed);
        uint64_t totalNodes=0;
        uint64_t totalSearchTimeMs=0;
        for(const char* fen:CALVIN_BENCH_FENS){
            if(!board.set_fen(fen)){UCI_OUTPUT_ENABLED.store(previous,std::memory_order_relaxed);throw std::runtime_error("invalid built-in Bench FEN");}
            // Java Bench calls Search.clearHistory() before every FEN. With
            // ParallelSearcher this clears the shared TT and worker histories.
            clear_parallel_history();
            *threadBoards[0]=board;stop.store(false,std::memory_order_relaxed);
            SearchLimits limits;limits.depth=10;
            // Java measures only Search.search(), not FEN setup, history
            // clearing, TT aging, or its post-search System.gc() call.
            const auto searchStarted=std::chrono::steady_clock::now();
            const auto result=searchers[0]->run(limits,true,searchStarted);
            const auto searchElapsed=std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now()-searchStarted).count();
            totalNodes+=result.nodes;
            if(searchElapsed>0)totalSearchTimeMs+=static_cast<uint64_t>(searchElapsed);
            // Java ParallelSearcher.search() advances TT age once after each
            // completed search; the following Bench position clears it again.
            tt.new_search();
        }
        UCI_OUTPUT_ENABLED.store(previous,std::memory_order_relaxed);
        if(printResult){
            // Preserve Java's integer operation order: (nodes / millis) * 1000.
            const uint64_t nps=totalSearchTimeMs>0?(totalNodes/totalSearchTimeMs)*1000:0;
            std::cout<<totalNodes<<" nodes "<<nps<<" nps"<<std::endl;
        }
    }
    // Java UCICommandType.CommandConsumer catches command-level exceptions, emits
    // an UCI error, and continues processing subsequent input lines. Keep the
    // same isolation boundary in native mode so one malformed command cannot
    // terminate a tournament-engine session.
    void command(const std::string& line){
        try {
            command_impl(line);
        } catch(const std::exception& error) {
            std::cout << "info error error processing command " << error.what() << std::endl;
        } catch(...) {
            std::cout << "info error error processing command unknown native exception" << std::endl;
        }
    }
    void loop(){std::string line;while(!quit&&std::getline(std::cin,line)){command(line);}finish_search();}
};

} // namespace calvin

int run_data_debugger(const char* inputPath,const char* outputPath){
    std::ifstream input(inputPath);
    if(!input){std::cerr<<"data-debugger: cannot open input file "<<inputPath<<std::endl;return 2;}
    std::ofstream output(outputPath,std::ios::app);
    if(!output){std::cerr<<"data-debugger: cannot open output file "<<outputPath<<std::endl;return 2;}

    // Java DataDebugger writes only complete batches of 10,000 rows. Its final
    // partial batch is intentionally not flushed; preserve that source behavior.
    constexpr size_t BATCH_SIZE=10000;
    std::vector<std::string> batch;
    batch.reserve(BATCH_SIZE);
    uint64_t count=0,filtered=0;
    std::string line;
    auto flush=[&](){
        for(const auto& item:batch)output<<item<<'\n';
        output.flush();
        if(!output)throw std::runtime_error("failed to append filtered training data");
        batch.clear();
    };
    auto trim=[](const std::string& value){
        const auto first=value.find_first_not_of(" \t\r\n\f\v");
        if(first==std::string::npos)return std::string{};
        const auto last=value.find_last_not_of(" \t\r\n\f\v");
        return value.substr(first,last-first+1);
    };
    auto parse_java_int=[](const std::string& value){
        size_t used=0;
        const long parsed=std::stol(value,&used,10);
        if(used!=value.size()||parsed<std::numeric_limits<int>::min()||parsed>std::numeric_limits<int>::max())
            throw std::invalid_argument("invalid Java integer");
        return static_cast<int>(parsed);
    };

    try{
        while(std::getline(input,line)){
            ++count;
            if(count%1000000==0)std::cout<<"count: "<<count<<", filtered: "<<filtered<<std::endl;

            // Match String.split("\\|"): split on every pipe and discard
            // trailing empty fields. DataDebugger consumes only fields 0..2.
            std::vector<std::string> parts;
            size_t begin=0;
            while(true){
                const size_t separator=line.find('|',begin);
                if(separator==std::string::npos){parts.push_back(line.substr(begin));break;}
                parts.push_back(line.substr(begin,separator-begin));
                begin=separator+1;
            }
            if(!line.empty())while(!parts.empty()&&parts.back().empty())parts.pop_back();
            if(parts.size()<3){
                std::cerr<<"data-debugger: malformed line "<<count<<" (expected FEN | score | result)"<<std::endl;
                return 3;
            }

            int score;
            std::string result;
            try{
                // Java trims all three fields, although the FEN is retained only
                // as part of the original line written to the output.
                (void)trim(parts[0]);
                score=parse_java_int(trim(parts[1]));
                result=trim(parts[2]);
            }catch(const std::exception&){
                std::cerr<<"data-debugger: invalid score/result on line "<<count<<std::endl;
                return 3;
            }

            // Java Math.abs(Integer.MIN_VALUE) overflows to itself; reproduce
            // that defined Java int result without invoking C++ signed overflow.
            const bool tooHigh=score!=std::numeric_limits<int>::min()&&std::abs(score)>=10000;
            const std::string normalized=calvin::lower_ascii(result);
            const bool badResult=(score>=1000&&normalized=="0.0")||(score<=-1000&&normalized=="1.0");
            if(tooHigh||badResult){++filtered;continue;}

            batch.push_back(line);
            if(batch.size()==BATCH_SIZE)flush();
        }
    }catch(const std::exception& error){
        std::cerr<<"data-debugger: "<<error.what()<<std::endl;
        return 4;
    }

    // Deliberately no final flush: the original Java utility drops a partial batch.
    std::cout<<"total positions: "<<count<<"\nfiltered positions: "<<filtered<<std::endl;
    return 0;
}

int main(int argc,char**argv){
    using namespace calvin;
    if(argc==4&&std::string(argv[1])=="data-debugger")return run_data_debugger(argv[2],argv[3]);
    if(argc>1&&std::string(argv[1])=="--selftest-uci-clock"){
        std::string reason;
        if(!self_test_uci_clock_limits(reason)){std::cerr<<"FAIL: "<<reason<<std::endl;return 1;}
        std::cout<<"PASS: "<<reason<<std::endl;return 0;
    }
    if(argc>1&&std::string(argv[1])=="--selftest-uci-clock-parser"){
        std::string reason;
        if(!UCIEngine::self_test_uci_clock_parser(reason)){std::cerr<<"FAIL: "<<reason<<std::endl;return 1;}
        std::cout<<"PASS: "<<reason<<std::endl;return 0;
    }
#ifdef CALVIN_TESTING
    if(argc>1&&std::string(argv[1])=="--selftest-parallel-result"){
        std::string reason;
        if(!self_test_parallel_result_selection(reason)){std::cerr<<"FAIL: "<<reason<<std::endl;return 1;}
        std::cout<<"PASS: "<<reason<<std::endl;return 0;
    }
#endif
    if(argc>1&&std::string(argv[1])=="--version"){std::cout<<"Calvin 6.1.1 C++ Native Port"<<std::endl;return 0;}
    if(!NET.load()){std::cerr<<"Calvin: unable to load embedded or sidecar calvin1024_16b_hobbes_data.nnue network"<<std::endl;return 2;}
    UCIEngine engine;
    if(argc>1&&std::string(argv[1])=="bench"){engine.run_bench_once(false);engine.run_bench_once(false);engine.run_bench_once(true);return 0;}
    engine.loop();return 0;
}

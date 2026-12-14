// Calvin 6.2.0-SNAPSHOT native C++ port (source-derived implementation).
// Based on Calvin by Dan Kelsey (MIT License; see LICENSE).
// Native conversion implementation: 2026.
// This port implements Calvin's 768x1024, 8-bucket SCReLU NNUE and a documented
// core UCI subset. Search/move-generation are native C++ implementations of
// the source engine's design; see PORT-AUDIT.md for remaining parity gaps.

#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <iterator>
#include <limits>
#include <mutex>
#include <shared_mutex>
#include <numeric>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(__aarch64__) || defined(__ARM_NEON)
  #include <arm_neon.h>
  #define CALVIN_NEON 1
#else
  #define CALVIN_NEON 0
#endif

#ifdef CALVIN_EMBEDDED_NET
extern "C" {
extern const unsigned char calvin_net_begin[];
extern const unsigned char calvin_net_end[];
}
#endif

namespace calvin {

constexpr int MAX_PLY = 96;
constexpr int INF = 32000;
constexpr int MATE = 30000;
constexpr int MATE_BOUND = MATE - MAX_PLY;
constexpr int HIDDEN = 1024;
constexpr int INPUTS = 768;
constexpr int BUCKETS = 8;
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
    uint64_t castleRook[4][64]{};
    uint64_t ep[8]{};
    Zobrist() {
        uint64_t x = 0x6a09e667f3bcc909ULL;
        auto next = [&]() { x += 0x9e3779b97f4a7c15ULL; uint64_t z=x; z=(z^(z>>30))*0xbf58476d1ce4e5b9ULL; z=(z^(z>>27))*0x94d049bb133111ebULL; return z^(z>>31); };
        for (auto& row : piece) for (auto& v : row) v = next();
        side = next(); for (auto& v : castle) v = next();
        for(auto& row:castleRook)for(auto& v:row)v=next();
        for (auto& v : ep) v = next();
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

class Board {
public:
    std::array<int,64> sq{};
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

    Board() { set_startpos(); }

    void set_startpos() {
        sq.fill(0);
        const int back[8] = {ROOK, KNIGHT, BISHOP, QUEEN, KING, BISHOP, KNIGHT, ROOK};
        for (int f=0; f<8; ++f) {
            sq[square(f,0)] = make_piece(back[f], WHITE);
            sq[square(f,1)] = make_piece(PAWN, WHITE);
            sq[square(f,6)] = make_piece(PAWN, BLACK);
            sq[square(f,7)] = make_piece(back[f], BLACK);
        }
        white_to_move = true; rights = 15; castle_rook_squares={{7,0,63,56}}; ep = NO_SQ; halfmove = 0; fullmove = 1;
        refresh_key(); key_history.clear(); key_history.push_back(key);
    }

    bool set_fen(const std::string& fen) {
        std::istringstream in(fen); std::string placement, stm, cast, epsq; int hm=0, fm=1;
        if (!(in >> placement >> stm >> cast >> epsq)) return false;
        in >> hm >> fm;
        sq.fill(0); int r=7, f=0;
        for (char c : placement) {
            if (c == '/') { if (f != 8 || r == 0) return false; --r; f=0; continue; }
            if (c >= '1' && c <= '8') { f += c-'0'; if (f > 8) return false; continue; }
            int colour = std::isupper(static_cast<unsigned char>(c)) ? WHITE : BLACK;
            char q = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            int t = q=='p'?PAWN:q=='n'?KNIGHT:q=='b'?BISHOP:q=='r'?ROOK:q=='q'?QUEEN:q=='k'?KING:-1;
            if (t < 0 || f >= 8 || r < 0) return false;
            sq[square(f++,r)] = make_piece(t,colour);
        }
        if (r != 0 || f != 8) return false;
        white_to_move = stm == "w"; rights=0; castle_rook_squares={{NO_SQ,NO_SQ,NO_SQ,NO_SQ}};
        if(cast!="-"){
            const int wk=king_square(WHITE), bk=king_square(BLACK);
            auto findRook=[&](int side,bool kingSide)->int{
                const int rank=side==WHITE?0:7;
                const int king=side==WHITE?wk:bk;
                if(king==NO_SQ||rank_of(king)!=rank) return NO_SQ;
                int found=NO_SQ;
                for(int file=0;file<8;++file){
                    if(kingSide ? file<=file_of(king) : file>=file_of(king)) continue;
                    const int sqr=square(file,rank);
                    if(sq[sqr]!=make_piece(ROOK,side)) continue;
                    if(found==NO_SQ||(kingSide?file>file_of(found):file<file_of(found))) found=sqr;
                }
                return found;
            };
            for(char ch:cast){
                int idx=-1,rookSq=NO_SQ;
                if(ch=='K'){idx=CASTLE_WK;rookSq=findRook(WHITE,true);}
                else if(ch=='Q'){idx=CASTLE_WQ;rookSq=findRook(WHITE,false);}
                else if(ch=='k'){idx=CASTLE_BK;rookSq=findRook(BLACK,true);}
                else if(ch=='q'){idx=CASTLE_BQ;rookSq=findRook(BLACK,false);}
                else if(ch>='A'&&ch<='H'){
                    if(wk==NO_SQ||rank_of(wk)!=0) return false;
                    const int file=ch-'A'; if(file==file_of(wk)) return false;
                    idx=file<file_of(wk)?CASTLE_WQ:CASTLE_WK; rookSq=square(file,0);
                } else if(ch>='a'&&ch<='h'){
                    if(bk==NO_SQ||rank_of(bk)!=7) return false;
                    const int file=ch-'a'; if(file==file_of(bk)) return false;
                    idx=file<file_of(bk)?CASTLE_BQ:CASTLE_BK; rookSq=square(file,7);
                } else return false;
                if(rookSq==NO_SQ||sq[rookSq]!=make_piece(ROOK,idx<2?WHITE:BLACK))return false;
                castle_rook_squares[idx]=rookSq; rights|=CASTLE_BITS[idx];
            }
        }
        ep = NO_SQ; if (epsq != "-") { if (!parse_square(epsq,ep)) return false; }
        halfmove=std::max(0,hm); fullmove=std::max(1,fm);
        refresh_key(); key_history.clear(); key_history.push_back(key); return true;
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

    void refresh_key() {
        key=0; pawn_key=0; non_pawn_keys={};
        for(int s=0;s<64;++s) if(sq[s]) {
            const int pc=sq[s], type=type_of(pc), side=colour_of(pc);
            const uint64_t pieceKey=Z.piece[pc][s];
            key ^= pieceKey;
            if(type==PAWN) pawn_key ^= pieceKey;
            else if(type!=KING) non_pawn_keys[side] ^= pieceKey;
        }
        if(!white_to_move) key^=Z.side;
        key ^= Z.castle[rights&15];
        for(int idx=0;idx<4;++idx)if((rights&CASTLE_BITS[idx])&&castle_rook_squares[idx]>=0)
            key^=Z.castleRook[idx][castle_rook_squares[idx]];
        if(ep!=NO_SQ) key ^= Z.ep[file_of(ep)];
    }

    int king_square(int colour) const {
        int k=make_piece(KING,colour); for(int s=0;s<64;++s) if(sq[s]==k) return s; return NO_SQ;
    }
    int count_piece(int colour, int type) const {
        int n=0; int pc=make_piece(type,colour); for(int p:sq) if(p==pc) ++n; return n;
    }
    bool has_non_pawn_material(int colour) const {
        return count_piece(colour,KNIGHT)+count_piece(colour,BISHOP)+count_piece(colour,ROOK)+count_piece(colour,QUEEN)>0;
    }
    bool attacked(int target, int by) const {
        if(target<0) return false;
        int tf=file_of(target), tr=rank_of(target);
        int pawnRank=tr+(by==WHITE?-1:1);
        for(int df : {-1,1}) { int f=tf+df; if(f>=0&&f<8&&pawnRank>=0&&pawnRank<8&&sq[square(f,pawnRank)]==make_piece(PAWN,by)) return true; }
        static const int nd[8][2]={{1,2},{2,1},{2,-1},{1,-2},{-1,-2},{-2,-1},{-2,1},{-1,2}};
        for(auto& d:nd){int f=tf+d[0],r=tr+d[1];if(f>=0&&f<8&&r>=0&&r<8&&sq[square(f,r)]==make_piece(KNIGHT,by))return true;}
        for(int df=-1;df<=1;++df) for(int dr=-1;dr<=1;++dr) if(df||dr){int f=tf+df,r=tr+dr;if(f>=0&&f<8&&r>=0&&r<8&&sq[square(f,r)]==make_piece(KING,by))return true;}
        for(int df=-1;df<=1;++df) for(int dr=-1;dr<=1;++dr) if(df||dr){
            int f=tf+df,r=tr+dr,dist=1;
            while(f>=0&&f<8&&r>=0&&r<8){int pc=sq[square(f,r)];if(pc){if(colour_of(pc)==by){int t=type_of(pc);if(t==QUEEN||(dist==1&&t==KING)||(df==0||dr==0?t==ROOK:t==BISHOP))return true;}break;}f+=df;r+=dr;++dist;}
        }
        return false;
    }
    bool in_check(int colour=-1) const { if(colour<0) colour=white_to_move?WHITE:BLACK; int k=king_square(colour); return attacked(k,1-colour); }

    Undo do_move(Move m) {
        Undo u; u.move=m; u.rights=rights; u.ep=ep; u.halfmove=halfmove; u.fullmove=fullmove;
        u.key=key; u.pawn_key=pawn_key; u.non_pawn_keys=non_pawn_keys; u.castle_rook_squares=castle_rook_squares;
        int us=white_to_move?WHITE:BLACK; int from=m.from(),to=m.to();
        u.moving=sq[from];
        if (m.castle()) {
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
            sq[from]=0;
            if(rookFrom>=0&&rookFrom<64) sq[rookFrom]=0;
            sq[u.castle_king_to]=u.moving;
            sq[u.castle_rook_to]=u.castle_rook_piece;
        } else {
            u.captured_sq=m.ep()?to+(us==WHITE?-8:8):to;
            u.captured=sq[u.captured_sq];
            sq[from]=0;
            if(m.ep()) sq[u.captured_sq]=0;
            int placed=m.promotion()?make_piece(m.promo_type(),us):u.moving;
            sq[to]=placed;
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
        white_to_move=!white_to_move; refresh_key(); key_history.push_back(key); return u;
    }

    Undo do_null() {
        Undo u; u.null_move=true; u.rights=rights; u.ep=ep; u.halfmove=halfmove; u.fullmove=fullmove;
        u.key=key; u.pawn_key=pawn_key; u.non_pawn_keys=non_pawn_keys; u.castle_rook_squares=castle_rook_squares;
        ep=NO_SQ; white_to_move=!white_to_move; refresh_key(); return u;
    }

    void undo_move(const Undo& u) {
        if(!u.null_move && !key_history.empty()) key_history.pop_back();
        white_to_move=!white_to_move;
        rights=u.rights; ep=u.ep; halfmove=u.halfmove; fullmove=u.fullmove; key=u.key;
        pawn_key=u.pawn_key; non_pawn_keys=u.non_pawn_keys; castle_rook_squares=u.castle_rook_squares;
        if(u.null_move) return;
        int from=u.move.from(),to=u.move.to();
        if(u.move.castle()) {
            sq[u.castle_king_to]=0;
            sq[u.castle_rook_to]=0;
            sq[from]=u.moving;
            sq[u.castle_rook_from]=u.castle_rook_piece;
        } else {
            sq[from]=u.moving;
            sq[to]=0;
            if(u.captured) sq[u.captured_sq]=u.captured;
        }
    }

    bool drawn() const {
        if(halfmove>=100) return true;
        if(key_history.size()>1) {
            int repetitions=0; int start=std::max(0,static_cast<int>(key_history.size())-1-halfmove);
            for(int i=static_cast<int>(key_history.size())-3;i>=start;i-=2) if(key_history[i]==key && ++repetitions>=2) return true;
        }
        int material=0, knights=0, bishops=0; int bishopColour=-1; bool sameBishopColour=true;
        for(int s=0;s<64;++s) if(sq[s]) { int t=type_of(sq[s]); if(t==PAWN||t==ROOK||t==QUEEN) return false; if(t==KNIGHT) ++knights; if(t==BISHOP){++bishops;int c=(file_of(s)+rank_of(s))&1;if(bishopColour<0)bishopColour=c;else if(c!=bishopColour)sameBishopColour=false;} if(t==KNIGHT||t==BISHOP) ++material; }
        return material<=1 || (knights==0 && bishops>0 && sameBishopColour);
    }
};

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

bool add_legal(Board& b, Move m, std::vector<Move>& out) {
    int us=b.white_to_move?WHITE:BLACK;
    if(m.castle()&&!castle_path_legal(b,m,us)) return false;
    Undo u=b.do_move(m); bool legal=!b.in_check(us); b.undo_move(u);
    if(legal) out.push_back(m);
    return legal;
}

std::vector<Move> generate_legal(Board& b, bool capturesOnly=false) {
    std::vector<Move> out; out.reserve(64); const int us=b.white_to_move?WHITE:BLACK; const int them=1-us;
    for(int from=0;from<64;++from) {
        int pc=b.sq[from]; if(!pc||colour_of(pc)!=us) continue;
        int t=type_of(pc), f=file_of(from), r=rank_of(from);
        if(t==PAWN) {
            int dir=us==WHITE?1:-1, oneR=r+dir;
            if(oneR>=0&&oneR<8) {
                int to=square(f,oneR);
                if(!b.sq[to]) {
                    if(oneR==(us==WHITE?7:0)) {
                        for(int fl:{PROMOTE_Q,PROMOTE_R,PROMOTE_B,PROMOTE_N}) add_legal(b,Move(from,to,fl),out);
                    } else if(!capturesOnly) {
                        add_legal(b,Move(from,to),out);
                        int twoR=r+2*dir;
                        if(r==(us==WHITE?1:6)&&!b.sq[square(f,twoR)]) add_legal(b,Move(from,square(f,twoR),DOUBLE_PUSH),out);
                    }
                }
                for(int df:{-1,1}) { int nf=f+df;if(nf<0||nf>7)continue;int ct=square(nf,oneR);if(b.sq[ct]&&colour_of(b.sq[ct])==them){if(oneR==(us==WHITE?7:0)){for(int fl:{PROMOTE_Q,PROMOTE_R,PROMOTE_B,PROMOTE_N})add_legal(b,Move(from,ct,fl),out);}else add_legal(b,Move(from,ct),out);}else if(ct==b.ep)add_legal(b,Move(from,ct,EN_PASSANT),out); }
            }
            continue;
        }
        if(t==KNIGHT) {
            static const int d[8][2]={{1,2},{2,1},{2,-1},{1,-2},{-1,-2},{-2,-1},{-2,1},{-1,2}};
            for(auto& x:d){int nf=f+x[0],nr=r+x[1];if(nf<0||nf>7||nr<0||nr>7)continue;int to=square(nf,nr);if(!b.sq[to]||colour_of(b.sq[to])==them){if(!capturesOnly||b.sq[to])add_legal(b,Move(from,to),out);}}
            continue;
        }
        if(t==KING) {
            for(int df=-1;df<=1;++df)for(int dr=-1;dr<=1;++dr)if(df||dr){int nf=f+df,nr=r+dr;if(nf<0||nf>7||nr<0||nr>7)continue;int to=square(nf,nr);if(!b.sq[to]||colour_of(b.sq[to])==them){if(!capturesOnly||b.sq[to])add_legal(b,Move(from,to),out);}}
            if(!capturesOnly) {
                const int rank=us==WHITE?0:7;
                if(rank_of(from)==rank) {
                    for(int wing=0;wing<2;++wing) {
                        const int idx=2*us+wing;
                        if(!(b.rights&CASTLE_BITS[idx])) continue;
                        const int rookFrom=b.castle_rook_squares[idx];
                        if(rookFrom<0||rookFrom>=64) continue;
                        const int kingTo=square(wing==0?6:2,rank);
                        const int target=UCI_CHESS960?rookFrom:kingTo;
                        add_legal(b,Move(from,target,CASTLING),out);
                    }
                }
            }
            continue;
        }
        const int dirs[8][2]={{1,0},{-1,0},{0,1},{0,-1},{1,1},{1,-1},{-1,1},{-1,-1}};
        for(int di=0;di<8;++di){bool diagonal=di>=4;if(t==BISHOP&&!diagonal)continue;if(t==ROOK&&diagonal)continue;int nf=f+dirs[di][0],nr=r+dirs[di][1];while(nf>=0&&nf<8&&nr>=0&&nr<8){int to=square(nf,nr);if(!b.sq[to]){if(!capturesOnly)add_legal(b,Move(from,to),out);}else{if(colour_of(b.sq[to])==them)add_legal(b,Move(from,to),out);break;}nf+=dirs[di][0];nr+=dirs[di][1];}}
    }
    return out;
}

constexpr int CALVIN_SEE_VALUES[6] = {102, 320, 338, 493, 906, 0};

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
    b.sq[from] = 0;
    b.sq[target] = attacker;
    // A king cannot be used as an attacker if the target remains defended.
    if (attackerType == KING && b.attacked(target, 1 - side)) {
        b.sq[from] = attacker;
        b.sq[target] = oldTarget;
        return 0;
    }
    int reply = exchange_gain(b, target, 1 - side, attackerType, depth + 1);
    b.sq[from] = attacker;
    b.sq[target] = oldTarget;
    return std::max(0, CALVIN_SEE_VALUES[occupantType] - reply);
}

bool see_ge(const Board& board, Move move, int threshold) {
    if (!move) return false;
    int side = board.white_to_move ? WHITE : BLACK;
    int moving = board.sq[move.from()];
    if (!moving) return false;
    int capturedSquare = move.ep() ? move.to() + (side == WHITE ? -8 : 8) : move.to();
    int captured = board.sq[capturedSquare];
    int immediate = captured ? CALVIN_SEE_VALUES[type_of(captured)] : 0;
    int occupantType = type_of(moving);
    if (move.promotion()) {
        immediate += CALVIN_SEE_VALUES[move.promo_type()] - CALVIN_SEE_VALUES[PAWN];
        occupantType = move.promo_type();
    }
    Board after = board;
    after.sq[move.from()] = 0;
    if (move.ep()) after.sq[capturedSquare] = 0;
    after.sq[move.to()] = make_piece(occupantType, side);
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

// --- Calvin NNUE: 8 input buckets, 768 features, 1024 hidden units, SCReLU ---
struct Network {
    std::vector<int16_t> inputWeights;
    std::array<int16_t,HIDDEN> inputBias{};
    std::array<int16_t,HIDDEN*2> outputWeights{};
    int16_t outputBias=0;
    bool loaded=false;

    bool load() {
        const unsigned char* data=nullptr; size_t size=0;
#ifdef CALVIN_EMBEDDED_NET
        data=calvin_net_begin; size=static_cast<size_t>(calvin_net_end-calvin_net_begin);
#else
        std::ifstream f("calvin1024_8b.nnue",std::ios::binary);
        if(!f) f.open("./calvin/calvin1024_8b.nnue",std::ios::binary);
        if(!f) return false;
        std::vector<unsigned char> bytes((std::istreambuf_iterator<char>(f)),{});
        size=bytes.size();
        if(size<((static_cast<size_t>(BUCKETS)*INPUTS*HIDDEN+HIDDEN+2*HIDDEN+1)*2))return false;
        auto val=[&](size_t i){return bytes[i];};
        inputWeights.resize(static_cast<size_t>(BUCKETS)*INPUTS*HIDDEN); size_t sidecar_off=0;
        for(auto& x:inputWeights){uint16_t u=static_cast<uint16_t>(val(sidecar_off))|static_cast<uint16_t>(val(sidecar_off+1)<<8);x=static_cast<int16_t>(u);sidecar_off+=2;}
        for(auto& x:inputBias){uint16_t u=static_cast<uint16_t>(val(sidecar_off))|static_cast<uint16_t>(val(sidecar_off+1)<<8);x=static_cast<int16_t>(u);sidecar_off+=2;}
        for(auto& x:outputWeights){uint16_t u=static_cast<uint16_t>(val(sidecar_off))|static_cast<uint16_t>(val(sidecar_off+1)<<8);x=static_cast<int16_t>(u);sidecar_off+=2;}
        uint16_t u=static_cast<uint16_t>(val(sidecar_off))|static_cast<uint16_t>(val(sidecar_off+1)<<8);outputBias=static_cast<int16_t>(u);loaded=true;return true;
#endif
        const size_t required=(static_cast<size_t>(BUCKETS)*INPUTS*HIDDEN+HIDDEN+2*HIDDEN+1)*2;
        if(!data||size<required)return false;
        inputWeights.resize(static_cast<size_t>(BUCKETS)*INPUTS*HIDDEN); size_t off=0;
        auto read16=[&](){uint16_t u=static_cast<uint16_t>(data[off])|static_cast<uint16_t>(static_cast<uint16_t>(data[off+1])<<8);off+=2;return static_cast<int16_t>(u);};
        for(auto& x:inputWeights)x=read16();
        for(auto& x:inputBias)x=read16();
        for(auto& x:outputWeights)x=read16();
        outputBias=read16(); loaded=true; return true;
    }
    const int16_t* bucket_weights(int bucket) const { return inputWeights.data()+static_cast<size_t>(bucket)*INPUTS*HIDDEN; }
};
Network NET;

static constexpr int KING_BUCKET[64]={
    0,1,2,3,3,2,1,0,
    4,4,5,5,5,5,4,4,
    6,6,6,6,6,6,6,6,
    6,6,6,6,6,6,6,6,
    6,6,6,6,6,6,6,6,
    7,7,7,7,7,7,7,7,
    7,7,7,7,7,7,7,7,
    7,7,7,7,7,7,7,7
};

struct Accumulator { std::array<int16_t,HIDDEN> white{}; std::array<int16_t,HIDDEN> black{}; };

int feature_index(int piece, int sq, int pieceColour, int perspective, bool mirror) {
    int oriented=(perspective==WHITE?sq:flip_rank(sq)); if(mirror)oriented=flip_file(oriented);
    int colourOffset=(pieceColour==perspective?0:384);
    return colourOffset+piece*64+oriented;
}

void apply_feature(std::array<int16_t,HIDDEN>& acc, const int16_t* weights, int idx, int sign) {
    const int16_t* w=weights+static_cast<size_t>(idx)*HIDDEN;
#if CALVIN_NEON
    for(int i=0;i<HIDDEN;i+=8){int16x8_t a=vld1q_s16(acc.data()+i),b=vld1q_s16(w+i);a=sign>0?vaddq_s16(a,b):vsubq_s16(a,b);vst1q_s16(acc.data()+i,a);}
#else
    for(int i=0;i<HIDDEN;++i) acc[i]=static_cast<int16_t>(static_cast<uint16_t>(acc[i])+static_cast<uint16_t>(sign*w[i]));
#endif
}

void rebuild_perspective(const Board& b, int perspective, std::array<int16_t,HIDDEN>& acc) {
    int king=b.king_square(perspective); if(king==NO_SQ){acc.fill(0);return;}
    bool mirror=file_of(king)>3; int orientedKing=perspective==WHITE?king:flip_rank(king); int bucket=KING_BUCKET[orientedKing];
    std::copy(NET.inputBias.begin(),NET.inputBias.end(),acc.begin()); const int16_t* weights=NET.bucket_weights(bucket);
    for(int s=0;s<64;++s){int pc=b.sq[s];if(!pc)continue;int idx=feature_index(type_of(pc),s,colour_of(pc),perspective,mirror);apply_feature(acc,weights,idx,+1);}
}

void rebuild_accumulator(const Board& b, Accumulator& a) { rebuild_perspective(b,WHITE,a.white); rebuild_perspective(b,BLACK,a.black); }

void update_accumulator(const Board& after, const Undo& u, const Accumulator& prev, Accumulator& next) {
    if(u.null_move){next=prev;return;}
    next=prev; int us=after.white_to_move?BLACK:WHITE; Move m=u.move;
    struct Change{int piece,sq,colour,sign;}; Change ch[6]; int n=0;
    ch[n++]={type_of(u.moving),m.from(),us,-1};
    ch[n++]={m.promotion()?m.promo_type():type_of(u.moving),m.castle()?u.castle_king_to:m.to(),us,+1};
    if(u.captured)ch[n++]={type_of(u.captured),u.captured_sq,1-us,-1};
    if(m.castle()) { ch[n++]={ROOK,u.castle_rook_from,us,-1};ch[n++]={ROOK,u.castle_rook_to,us,+1}; }
    for(int perspective=0;perspective<2;++perspective){
        int oldKing=(perspective==us&&type_of(u.moving)==KING)?m.from():after.king_square(perspective);
        int newKing=after.king_square(perspective);
        bool oldMirror=file_of(oldKing)>3,newMirror=file_of(newKing)>3;
        int oldOrient=perspective==WHITE?oldKing:flip_rank(oldKing),newOrient=perspective==WHITE?newKing:flip_rank(newKing);
        int oldBucket=KING_BUCKET[oldOrient],newBucket=KING_BUCKET[newOrient];
        auto& target=perspective==WHITE?next.white:next.black;
        if(oldMirror!=newMirror||oldBucket!=newBucket){rebuild_perspective(after,perspective,target);continue;}
        const int16_t* weights=NET.bucket_weights(newBucket);
        for(int i=0;i<n;++i)apply_feature(target,weights,feature_index(ch[i].piece,ch[i].sq,ch[i].colour,perspective,newMirror),ch[i].sign);
    }
}

int nnue_forward(const Accumulator& a, int stm) {
    const auto& us=stm==WHITE?a.white:a.black; const auto& them=stm==WHITE?a.black:a.white;
    int64_t sum=0;
#if CALVIN_NEON
    int64x2_t sums[4]={vdupq_n_s64(0),vdupq_n_s64(0),vdupq_n_s64(0),vdupq_n_s64(0)};
    const int16x8_t zero=vdupq_n_s16(0), ceiling=vdupq_n_s16(255);
    for(int i=0;i<HIDDEN;i+=8){
        int16x8_t u=vminq_s16(vmaxq_s16(vld1q_s16(us.data()+i),zero),ceiling);
        int16x8_t t=vminq_s16(vmaxq_s16(vld1q_s16(them.data()+i),zero),ceiling);
        int16x8_t wu=vld1q_s16(NET.outputWeights.data()+i), wt=vld1q_s16(NET.outputWeights.data()+HIDDEN+i);
        int32x4_t ulo=vmovl_s16(vget_low_s16(u)), uhi=vmovl_s16(vget_high_s16(u));
        int32x4_t tlo=vmovl_s16(vget_low_s16(t)), thi=vmovl_s16(vget_high_s16(t));
        int32x4_t wulo=vmovl_s16(vget_low_s16(wu)), wuhi=vmovl_s16(vget_high_s16(wu));
        int32x4_t wtlo=vmovl_s16(vget_low_s16(wt)), wthi=vmovl_s16(vget_high_s16(wt));
        int32x4_t tu=vmulq_s32(vmulq_s32(ulo,ulo),wulo), tv=vmulq_s32(vmulq_s32(uhi,uhi),wuhi);
        int32x4_t uu=vmulq_s32(vmulq_s32(tlo,tlo),wtlo), vv=vmulq_s32(vmulq_s32(thi,thi),wthi);
        sums[0]=vaddq_s64(sums[0],vmovl_s32(vget_low_s32(tu))); sums[1]=vaddq_s64(sums[1],vmovl_s32(vget_high_s32(tu)));
        sums[2]=vaddq_s64(sums[2],vmovl_s32(vget_low_s32(tv))); sums[3]=vaddq_s64(sums[3],vmovl_s32(vget_high_s32(tv)));
        sums[0]=vaddq_s64(sums[0],vmovl_s32(vget_low_s32(uu))); sums[1]=vaddq_s64(sums[1],vmovl_s32(vget_high_s32(uu)));
        sums[2]=vaddq_s64(sums[2],vmovl_s32(vget_low_s32(vv))); sums[3]=vaddq_s64(sums[3],vmovl_s32(vget_high_s32(vv)));
    }
    for(auto& v:sums)sum+=vgetq_lane_s64(v,0)+vgetq_lane_s64(v,1);
#else
    for(int i=0;i<HIDDEN;++i){int u=std::clamp<int>(us[i],0,255),t=std::clamp<int>(them[i],0,255);sum+=static_cast<int64_t>(u)*u*NET.outputWeights[i]+static_cast<int64_t>(t)*t*NET.outputWeights[HIDDEN+i];}
#endif
    int64_t eval=sum/255+NET.outputBias; eval=eval*400/(255*64);
    return static_cast<int>(std::clamp<int64_t>(eval,-20000,20000));
}

bool same_accumulator(const Accumulator& a,const Accumulator& b) {
    return a.white==b.white && a.black==b.black;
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
struct TTEntry { uint64_t key=0; uint16_t move=0; int16_t score=0; int16_t eval=0; int8_t depth=-1; uint8_t bound=BOUND_NONE; uint8_t age=0; uint8_t pad=0; bool pv=false; };
class TranspositionTable {
    std::vector<TTEntry> table;
    uint8_t generation=0;
    mutable std::shared_mutex mutex;
public:
    void resize(int mb){
        std::unique_lock<std::shared_mutex> lock(mutex);
        size_t n=std::max<size_t>(1024,(static_cast<size_t>(std::clamp(mb,1,1024))*1024*1024)/sizeof(TTEntry));
        table.assign(n,TTEntry{});generation=0;
    }
    void clear(){std::unique_lock<std::shared_mutex> lock(mutex);std::fill(table.begin(),table.end(),TTEntry{});generation=0;}
    void new_search(){std::unique_lock<std::shared_mutex> lock(mutex);++generation;}
    bool probe(uint64_t key, TTEntry& out) const {
        std::shared_lock<std::shared_mutex> lock(mutex);
        if(table.empty()) return false;
        const TTEntry& e=table[key%table.size()];
        if(e.bound==BOUND_NONE||e.key!=key) return false;
        out=e; return true;
    }
    void store(uint64_t key,Move m,int score,int eval,int depth,Bound bound,int ply,bool pv=false){
        std::unique_lock<std::shared_mutex> lock(mutex);
        if(table.empty())return;
        TTEntry& e=table[key%table.size()];
        if(e.key!=key||depth>=e.depth-2||e.age!=generation){
            e.key=key;e.move=m.v;e.score=static_cast<int16_t>(score>MATE_BOUND?score+ply:score< -MATE_BOUND?score-ply:score);
            e.eval=static_cast<int16_t>(std::clamp(eval,-32767,32767));e.depth=static_cast<int8_t>(std::clamp(depth,-1,MAX_PLY));
            e.bound=bound;e.age=generation;e.pv=pv;
        }
    }
    int fill_permille() const {
        std::shared_lock<std::shared_mutex> lock(mutex);
        if(table.empty()) return 0;
        size_t filled=0;
        for(size_t i=0;i<1000;++i){const size_t index=(i*table.size())/1000;if(table[index].bound!=BOUND_NONE&&table[index].age==generation)++filled;}
        return static_cast<int>(filled);
    }
    size_t bytes()const{std::shared_lock<std::shared_mutex> lock(mutex);return table.size()*sizeof(TTEntry);}
    static int score_from_tt(int s,int ply){return s>MATE_BOUND?s-ply:s< -MATE_BOUND?s+ply:s;}
};

struct SearchLimits {
    int depth = MAX_PLY;
    int64_t softTimeMs = -1;
    int64_t hardTimeMs = -1;
    uint64_t nodeLimit = 0; // Java SearchLimits treats UCI nodes as a soft, iteration-boundary limit.
    bool infinite = false;
    std::vector<Move> searchMoves;
};
struct SearchInfo {int depth=0,seldepth=0,score=0;uint64_t nodes=0;int64_t time=0;std::vector<Move> pv;};
struct NativeSearchResult { Move best{}; int depth=0; int seldepth=0; int score=0; uint64_t nodes=0; int64_t time=0; std::vector<Move> pv; };

class Searcher {
    Board& board; TranspositionTable& tt;
    std::atomic<bool>& stop;
    std::atomic<bool>& pondering;
    std::chrono::steady_clock::time_point start, hardDeadline;
    bool hasHardDeadline = false;
    int64_t softTimeMs = -1;
    int64_t hardTimeMs = -1;
    uint64_t nodeLimit = 0;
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

    bool should_stop() {
        if (stop.load(std::memory_order_relaxed)) return true;
        // Match Java's hard-limit polling cadence (SearchLimits checks every 4096 nodes).
        if (!pondering.load(std::memory_order_relaxed) && (nodes & 4095ULL) == 0 && hasHardDeadline &&
            std::chrono::steady_clock::now() >= hardDeadline) {
            stop.store(true, std::memory_order_relaxed);
            return true;
        }
        return false;
    }

    bool soft_limit_reached(int depth, int score, Move bestMove) const {
        if (pondering.load(std::memory_order_relaxed)) return false;
        if (softTimeMs < 0 && nodeLimit == 0) return false;
        if (nodeLimit > 0 && nodes >= nodeLimit) return true;
        if (softTimeMs < 0) return false;

        static constexpr double BM_STABILITY[] = {2.50, 1.20, 0.90, 0.80, 0.75};
        static constexpr double SCORE_STABILITY[] = {1.25, 1.15, 1.00, 0.94, 0.88};
        double scale = BM_STABILITY[std::min(bestMoveStability, 4)]
                     * SCORE_STABILITY[std::min(scoreStability, 4)];

        if (depth >= 5 && nodes > 0 && bestMove) {
            const double fraction = static_cast<double>(rootMoveNodes[bestMove.from()][bestMove.to()])
                                  / static_cast<double>(nodes);
            scale *= (1.70 - fraction) * 1.51;
        }
        if (depth >= 4 && std::abs(score) < MATE_BOUND) {
            const double complexity = 0.80 * std::log(static_cast<double>(depth))
                                     * std::abs(rootEval - score);
            scale *= 0.70 + std::min(200.0, std::max(0.0, complexity)) / 400.0;
        }
        scale = std::clamp(scale, 0.12, 2.45);
        int64_t adjusted = static_cast<int64_t>(softTimeMs * scale);
        const int64_t hardCap = std::max<int64_t>(0, hardTimeMs - 50); // UCI overhead default: 50 ms.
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
    static constexpr int QUIET_HIST_MAX = 8033;
    static constexpr int CAPT_HIST_MAX = 8488;
    static constexpr int CONT_HIST_MAX = 8003;
    static constexpr int SEE_VALUE[6] = {102, 320, 338, 493, 906, 0};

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
        int pawn=pawnCorrection[stm][p]*99/100;
        int white=whiteNonPawnCorrection[stm][w];
        int black=blackNonPawnCorrection[stm][b];
        int counter=0;
        if(ply>0&&stackMoves[ply-1]&&stackPieceTypes[ply-1]>=0)
            counter=counterCorrection[stm][stackPieceTypes[ply-1]][stackMoves[ply-1].to()]*96/100;
        return (pawn+white+black+counter)/64;
    }
    int correction_complexity(int ply) const {
        const int stm=board.white_to_move?WHITE:BLACK;
        const size_t p=correction_index(board.pawn_key);
        const size_t w=correction_index(board.non_pawn_keys[WHITE]);
        const size_t b=correction_index(board.non_pawn_keys[BLACK]);
        const int pawn=pawnCorrection[stm][p]*99/100;
        const int white=whiteNonPawnCorrection[stm][w];
        const int black=blackNonPawnCorrection[stm][b];
        int counter=0;
        if(ply>0&&stackMoves[ply-1]&&stackPieceTypes[ply-1]>=0)
            counter=counterCorrection[stm][stackPieceTypes[ply-1]][stackMoves[ply-1].to()]*96/100;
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
    int capture_score(const Board& b,Move m,bool qsearch=false)const{
        int cap=m.ep()?PAWN:(b.sq[m.to()]?type_of(b.sq[m.to()]):-1);
        if(cap<0)return 0;
        int attacker=type_of(b.sq[m.from()]);
        int hist=capture_history_score(b,m);
        int score=CALVIN_SEE_VALUES[cap]+hist/4;
        int seeThreshold=qsearch?(-score/5+20):(-score/4-2); // Java SeeQsNoisy* vs SeeNoisy* defaults.
        return (see_ge(b,m,seeThreshold)?1500000:-300000) + score * 16 - CALVIN_SEE_VALUES[attacker];
    }
    int move_score(const Board& b,Move m,Move hash,int ply,bool forceBadNoisy=false,bool qsearch=false)const{
        if(m.v==hash.v&&hash)return 2000000;
        int side = b.white_to_move ? WHITE : BLACK;
        int pieceType = type_of(b.sq[m.from()]);
        if(m.promotion()) {
            const int promotedType=m.promo_type();
            if(promotedType<KNIGHT || promotedType>QUEEN) return -1000000;
            const int promotionGain=CALVIN_SEE_VALUES[promotedType]-CALVIN_SEE_VALUES[PAWN];
            return (promotedType==QUEEN?1500000:-300000)+promotionGain;
        }
        if(m.ep()||b.sq[m.to()])return capture_score(b,m,qsearch);
        if(pieceType < 0) return 0;
        int hist=quietHistory[side][pieceType][m.to()] + continuation_score(m, pieceType, side, ply);
        // Java's killer stage can return a quiet checking move as a quiet killer:
        // it is first excluded from generated noisy/quiet lists, then scored here.
        if(!qsearch&&ply<MAX_PLY){if(killers[ply][0]==m.v)return 1300000;if(killers[ply][1]==m.v)return 1250000;}
        if(forceBadNoisy) return -300000 + hist;
        return (hist >= -217 ? 900000 : -500000) + hist;
    }
    void update_quiet(Move m,int ply,int depth,bool good){
        int side=board.white_to_move?WHITE:BLACK;
        int pieceType=type_of(board.sq[m.from()]);
        if(pieceType<0)return;
        int bonus = good ? std::min(207*depth,1202) : -std::min(200*depth,1255);
        auto& qh=quietHistory[side][pieceType][m.to()];
        qh=static_cast<int16_t>(gravity_update(qh,bonus,QUIET_HIST_MAX));
        for(int back : {1,2}) {
            int at=ply-back;
            if(at<0||!stackMoves[at]||stackPieceTypes[at]<0)continue;
            auto& ch=continuationHistory[cont_index(side,stackPieceTypes[at],stackMoves[at].to(),pieceType,m.to())];
            int cb=good?std::min(204*depth,1229):-std::min(205*depth,1067);
            ch=static_cast<int16_t>(gravity_update(ch,cb,CONT_HIST_MAX));
        }
        if(good&&ply<MAX_PLY&&killers[ply][0]!=m.v){killers[ply][1]=killers[ply][0];killers[ply][0]=m.v;}
    }
    void update_capture(Move m,int depth,bool good){
        int side=board.white_to_move?WHITE:BLACK;
        int attacker=type_of(board.sq[m.from()]);
        int victim=m.ep()?PAWN:(board.sq[m.to()]?type_of(board.sq[m.to()]):-1);
        if(attacker<0||victim<0)return;
        int bonus=good?std::min(192*depth,1250):-std::min(211*depth,1185);
        auto& h=captureHistory[side][attacker][m.to()][victim];
        h=static_cast<int16_t>(gravity_update(h,bonus,CAPT_HIST_MAX));
    }
    std::vector<Move> pv_line(int maxPly){Board copy=board;std::vector<Move> pv;for(int i=0;i<maxPly;++i){TTEntry e;if(!tt.probe(copy.key,e)||!e.move)break;Move m{ };m.v=e.move;auto legal=generate_legal(copy);auto it=std::find(legal.begin(),legal.end(),m);if(it==legal.end())break;pv.push_back(m);Undo u=copy.do_move(m);(void)u;}return pv;}

    int qsearch(int alpha,int beta,int ply){
        if(should_stop())return alpha;
        ++nodes; seldepth=std::max(seldepth,ply);
        if(ply>=MAX_PLY-1)return evaluate(board,accum[ply]);
        if(ply>0&&board.drawn())return 0;
        TTEntry te{};
        const bool ttHit=tt.probe(board.key,te);
        Move hash{}; if(ttHit)hash.v=te.move;
        int rawStaticEval=-INF, stand=-INF;
        Bound qBound=BOUND_UPPER;
        const bool check=board.in_check();
        if(!check){
            rawStaticEval=ttHit?te.eval:evaluate(board,accum[ply]);
            stand=rawStaticEval;
            if(ttHit){
                int tts=TranspositionTable::score_from_tt(te.score,ply);
                if(te.bound==BOUND_EXACT)stand=tts;
                else if(te.bound==BOUND_LOWER&&tts>=rawStaticEval)stand=tts;
                else if(te.bound==BOUND_UPPER&&tts<=rawStaticEval)stand=tts;
            }
            if(stand>=beta){
                if(!ttHit||te.bound==BOUND_NONE)tt.store(board.key,Move{},stand,rawStaticEval,-1,BOUND_LOWER,ply);
                return stand;
            }
            if(stand>alpha){alpha=stand;qBound=BOUND_EXACT;}
        }
        int bestScore=check?-INF:stand;
        const int futilityScore=bestScore+116; // Calvin QsFpMargin=116.
        auto moves=generate_legal(board,!check);
        std::vector<std::pair<int,Move>> rankedMoves;rankedMoves.reserve(moves.size());
        for(Move move:moves)rankedMoves.emplace_back(move_score(board,move,hash,ply,false,true),move);
        int moveCount=0;
        for(size_t moveIndex=0;moveIndex<rankedMoves.size();++moveIndex){
            // Match Java MovePicker's incremental selection-sort: only select the
            // next best move when it is actually requested by the search loop.
            size_t bestIndex=moveIndex;
            for(size_t candidate=moveIndex+1;candidate<rankedMoves.size();++candidate)
                if(rankedMoves[candidate].first>rankedMoves[bestIndex].first)bestIndex=candidate;
            if(bestIndex!=moveIndex)std::swap(rankedMoves[moveIndex],rankedMoves[bestIndex]);
            const auto& ranked=rankedMoves[moveIndex];
            Move m=ranked.second;
            ++moveCount;
            const int movingType=type_of(board.sq[m.from()]);
            const bool capture=m.ep()||board.sq[m.to()]!=0;
            const bool promotion=m.promotion();
            const bool quiet=!capture&&!promotion;
            const int capturedType=m.ep()?PAWN:(board.sq[m.to()]?type_of(board.sq[m.to()]):-1);
            const bool recapture=ply>0&&stackMoves[ply-1]&&stackMoves[ply-1].to()==m.to();
            if(!check&&capture&&!promotion&&!recapture&&capturedType>=0
                    &&stand+CALVIN_SEE_VALUES[capturedType]+108<alpha)continue; // Calvin DpMargin=108.
            if(!check&&capture&&!recapture&&futilityScore<=alpha&&!see_ge(board,m,1)){
                bestScore=std::max(bestScore,futilityScore);
                continue;
            }
            if(!check&&!recapture&&!see_ge(board,m,-42))continue; // Calvin QsSeeThreshold=-42.
            if(check&&moveCount>1&&quiet&&std::abs(bestScore)<=MATE_BOUND)break;
            Undo u=board.do_move(m);
            stackMoves[ply]=m;stackPieceTypes[ply]=static_cast<int8_t>(movingType);stackCaptures[ply]=static_cast<uint8_t>(capture);
            update_accumulator(board,u,accum[ply],accum[ply+1]);
            int score=-qsearch(-beta,-alpha,ply+1);
            board.undo_move(u);
            if(should_stop())return alpha;
            if(score>bestScore)bestScore=score;
            if(score>alpha){alpha=score;qBound=BOUND_EXACT;if(alpha>=beta){qBound=BOUND_LOWER;break;}}
        }
        if(check&&moveCount==0)return -MATE+ply;
        if(bestScore>=beta&&std::abs(bestScore)<=MATE_BOUND&&std::abs(beta)<=MATE_BOUND){
            bestScore=(bestScore+beta)/2; // Calvin's fail-medium qsearch fail-high.
            qBound=BOUND_LOWER;
        }
        if(!stop.load())tt.store(board.key,Move{},bestScore,rawStaticEval,-1,qBound,ply);
        return bestScore;
    }

    int search(int depth,int ply,int alpha,int beta,bool pvNode,bool cutNode=false,bool allowNull=true){
        if(should_stop())return alpha;
        ++nodes; seldepth=std::max(seldepth,ply);
        if(ply>0&&board.drawn())return 0;
        if(ply>=MAX_PLY-1)return board.in_check()?0:evaluate(board,accum[ply]);
        const bool rootNode=ply==0;
        const bool inCheck=board.in_check();
        if(depth<0)depth=0;
        if(ply<MAX_PLY){killers[ply+1]={0,0};stackFailHighCount[ply]=0;}
        alpha=std::max(alpha,-MATE+ply);beta=std::min(beta,MATE-ply);if(alpha>=beta)return alpha;
        const int originalAlpha=alpha;
        stackPvDistance[ply]=pvNode?0:(ply>0?stackPvDistance[ply-1]+1:0);
        const int priorReduction=rootNode?0:stackReduction[ply-1];
        const bool parentPvNode=stackPvDistance[ply]==1;
        const Move excludedMove=stackExcludedMoves[ply];
        const bool singularSearch=static_cast<bool>(excludedMove);
        Move ttMove{};
        TTEntry te{};
        const bool ttHit=!singularSearch&&tt.probe(board.key,te);
        const bool ttPv=pvNode||(ttHit&&te.pv);
        bool ttPrune=false;
        if(ttHit){
            ttMove.v=te.move;
            const int ttScore=TranspositionTable::score_from_tt(te.score,ply);
            if(!rootNode&&te.depth>=depth+(pvNode?2:0)&&(ttScore<=alpha||cutNode)){
                const bool within=te.bound==BOUND_EXACT
                    ||(te.bound==BOUND_UPPER&&ttScore<=alpha)
                    ||(te.bound==BOUND_LOWER&&ttScore>=beta);
                if(within){
                    ttPrune=true;
                    if(!pvNode)return ttScore;
                    --depth;
                } else if(depth<=6) {
                    ++depth;
                }
            }
        }
        // Internal iterative reductions match Calvin's PV/cut-node and TT-depth conditions.
        if(!rootNode&&(pvNode||cutNode)&&(!ttHit||!ttMove||te.depth<depth-4)&&depth>=4)--depth;
        if(depth<=0&&!inCheck)return qsearch(alpha,beta,ply);

        int rawStaticEval=-INF,uncorrectedEval=-INF,staticEval=0,complexity=0;
        if(singularSearch){
            rawStaticEval=stackRawStaticEval[ply];
            uncorrectedEval=rawStaticEval;
            staticEval=stackStaticEval[ply];
            complexity=stackComplexity[ply];
        } else if(!inCheck){
            rawStaticEval=ttHit?te.eval:evaluate(board,accum[ply]);
            uncorrectedEval=rawStaticEval;
            const int correction=ttMove?0:correction_value(ply);
            complexity=ttMove?0:correction_complexity(ply);
            staticEval=rawStaticEval+correction;
            if(ttHit){
                const int ttScore=TranspositionTable::score_from_tt(te.score,ply);
                const bool canUse=(te.bound==BOUND_EXACT)
                    ||(te.bound==BOUND_LOWER&&ttScore>=rawStaticEval)
                    ||(te.bound==BOUND_UPPER&&ttScore<=rawStaticEval);
                if(canUse){staticEval=ttScore;uncorrectedEval=ttScore;}
            }
        }
        if(!singularSearch){
            stackStaticEval[ply]=staticEval;
            stackRawStaticEval[ply]=rawStaticEval;
            stackComplexity[ply]=complexity;
            stackHasStaticEval[ply]=!inCheck;
        }

        // Calvin dynamic policy: reward/punish the previous quiet move based on the
        // current and previous static evaluations.
        if(!singularSearch&&!inCheck&&!rootNode&&stackMoves[ply-1]&&!stackCaptures[ply-1]
                &&!stackMoves[ply-1].promotion()&&stackHasStaticEval[ply-1]
                &&stackPieceTypes[ply-1]>=0){
            const int previousSide=1-(board.white_to_move?WHITE:BLACK);
            const int dynamicBonus=std::clamp(-10*(staticEval+stackStaticEval[ply-1]),-93,199);
            auto& qh=quietHistory[previousSide][stackPieceTypes[ply-1]][stackMoves[ply-1].to()];
            qh=static_cast<int16_t>(gravity_update(qh,dynamicBonus,QUIET_HIST_MAX));
        }
        // Hindsight extension: recover part of a parent reduction when the child
        // static evaluation says the position is substantially improving.
        if(!singularSearch&&!inCheck&&!rootNode&&priorReduction>=3&&stackHasStaticEval[ply-1]
                &&staticEval+stackStaticEval[ply-1]<2)++depth;

        const bool improving=!rootNode&&ply>1&&!inCheck&&staticEval>stackStaticEval[ply-2];
        const bool opponentWorsening=!rootNode&&!inCheck&&stackHasStaticEval[ply-1]
                &&staticEval+stackStaticEval[ply-1]>1;

        // Pre-move pruning: source defaults for reverse futility, razoring and
        // verified null-move pruning.
        if(!singularSearch&&!pvNode&&!inCheck){
            const int rfpMargin=depth*64-(improving?60:-2)-(opponentWorsening?13:-1)+(parentPvNode?16:-4);
            if(depth<=9&&std::abs(alpha)<MATE_BOUND&&staticEval-rfpMargin>=beta)
                return beta+(staticEval-beta)/3;
            if(depth<=4&&staticEval+473*depth<alpha){int razor=qsearch(alpha,alpha+1,ply);if(razor<alpha)return razor;}
            if(allowNull&&ply>0&&depth>=3&&std::abs(beta)<MATE_BOUND
                    &&board.has_non_pawn_material(board.white_to_move?WHITE:BLACK)
                    &&staticEval>=beta&&(!ttHit||cutNode
                    ||TranspositionTable::score_from_tt(te.score,ply)>=beta)){
                Undo nu=board.do_null();accum[ply+1]=accum[ply];
                int r=3+depth/2+std::min(4,std::max(0,(staticEval-beta)/204));
                int score=-search(depth-r,ply+1,-beta,-beta+1,false,!cutNode,false);
                board.undo_move(nu);
                if(score>=beta){
                    if(depth<=14)return std::abs(score)>MATE_BOUND?beta:score;
                    int verify=search(depth-r,ply,beta-1,beta,false,true,false);
                    if(verify>=beta)return score;
                }
            }
        }
        auto moves=generate_legal(board);
        if (ply == 0 && !rootSearchMoves.empty()) {
            moves.erase(std::remove_if(moves.begin(), moves.end(), [&](Move candidate) {
                return std::find(rootSearchMoves.begin(), rootSearchMoves.end(), candidate) == rootSearchMoves.end();
            }), moves.end());
        }
        if(moves.empty())return inCheck?-MATE+ply:0;
        struct RankedSearchMove { int score; Move move; bool forceBadNoisy; };
        std::vector<RankedSearchMove> rankedMoves;
        rankedMoves.reserve(moves.size());
        for(Move move:moves) {
            const bool boardQuiet = !move.ep() && !board.sq[move.to()] && !move.promotion();
            const bool killerQuiet = boardQuiet && ply<MAX_PLY
                && (killers[ply][0]==move.v || killers[ply][1]==move.v);
            const bool forceBadNoisy = !killerQuiet && (inCheck || (boardQuiet && move_gives_check(board, move)));
            rankedMoves.push_back({move_score(board,move,ttMove,ply,forceBadNoisy),move,forceBadNoisy});
        }
        int best=-INF,moveCount=0;Move bestMove{};int quietTried=0,captureTried=0;
        bool skipQuietMoves=false;
        std::vector<Move> quietsTried,capturesTried;
        for(size_t moveIndex=0;moveIndex<rankedMoves.size();++moveIndex){
            // Incremental selection sort mirrors MovePicker.selectionSort(), including
            // its stable-first tie behavior and early cutoff without sorting the tail.
            size_t bestIndex=moveIndex;
            for(size_t candidate=moveIndex+1;candidate<rankedMoves.size();++candidate)
                if(rankedMoves[candidate].score>rankedMoves[bestIndex].score)bestIndex=candidate;
            if(bestIndex!=moveIndex)std::swap(rankedMoves[moveIndex],rankedMoves[bestIndex]);
            const auto& ranked=rankedMoves[moveIndex];
            Move m=ranked.move;
            if(singularSearch&&m==excludedMove)continue;
            const uint64_t nodesBeforeMove=nodes;
            const int movingType=type_of(board.sq[m.from()]);
            const bool capture=m.ep()||board.sq[m.to()]!=0;
            const bool promotion=m.promotion();
            const bool boardQuiet=!capture&&!promotion;
            const bool ttMovePicked=ttMove&&m==ttMove;
            // Java's ScoredMove type for the hash move is TT_MOVE: neither quiet,
            // nor good-noisy, and with a zero history score regardless of move kind.
            const bool quiet=boardQuiet&&!ranked.forceBadNoisy&&!ttMovePicked;
            const bool goodNoisy=!ttMovePicked&&!quiet&&!ranked.forceBadNoisy&&ranked.score>=0;
            const int side=board.white_to_move?WHITE:BLACK;
            const int histScore=ttMovePicked?0:(capture
                ?capture_history_score(board,m)
                :(boardQuiet&&movingType>=0?quietHistory[side][movingType][m.to()]+continuation_score(m,movingType,side,ply):0));
            // Java's MovePicker.skipQuiets(true) removes the remaining quiet stages
            // from iteration. Skipped quiets must not increment moveCount.
            if(quiet&&skipQuietMoves)continue;
            ++moveCount;

            int extension=inCheck?1:0;
            int reduction=0;
            const int lmrMinMoves=(pvNode?4:3)+(rootNode?1:0);
            const bool doLmr=depth>=2&&moveCount>=lmrMinMoves&&(!goodNoisy||!ttPv);
            if(doLmr){
                const double base=capture?0.93:0.92;
                const double divisor=capture?3.07:3.09;
                int r=static_cast<int>(std::lround((base+
                    (std::log(static_cast<double>(moveCount))*std::log(static_cast<double>(std::max(1,depth))))/divisor)*1024.0));
                r-=ttPv?1264:0;
                r+=cutNode?1910:0;
                r+=!improving?275:0;
                r+=std::min(stackPvDistance[ply]*63,742);
                r-=static_cast<int>((histScore/(quiet?3419:3257))*1024);
                const int lmrFutilityMargin=101+depth*80+histScore/71;
                r+=(staticEval+lmrFutilityMargin<=alpha)?966:0;
                r+=(ply>0&&stackFailHighCount[ply-1]>2)?1088:0;
                r-=complexity/6096;
                reduction=std::max(0,r/1024);
                reduction=std::min(reduction,std::max(0,depth-1));
            }
            const int reducedDepth=depth-reduction;

            // Calvin's quiet futility, history, and late-move pruning thresholds.
            if(!pvNode&&!rootNode&&quiet&&!inCheck&&reducedDepth<=8){
                const int fpMargin=96+reducedDepth*76+histScore/87-moveCount*3;
                if(staticEval+fpMargin<=alpha){skipQuietMoves=true;continue;}
            }
            if(!rootNode&&quiet&&reducedDepth<=5&&histScore < -2366*depth-1007){skipQuietMoves=true;continue;}
            if(!pvNode&&!rootNode&&quiet&&!inCheck&&depth<=8){
                int threshold=(3+depth*39)/10;
                if(improving||staticEval>=beta)threshold=(1+depth*87)/10;
                if(moveCount>=threshold){skipQuietMoves=true;continue;}
            }
            const int badNoisyMargin=staticEval+113*depth+383*moveCount/133;
            if(!inCheck&&depth<6&&!goodNoisy&&badNoisyMargin<=alpha){
                if(std::abs(best)<=MATE_BOUND&&best<=badNoisyMargin)best=badNoisyMargin;
                break;
            }
            if(!pvNode&&!rootNode&&depth<=10&&moveCount>1&&!goodNoisy&&std::abs(best)<=MATE_BOUND){
                const int seeThreshold=quiet?-43*depth:-26*depth*depth;
                if(!see_ge(board,m,seeThreshold-histScore/128))continue;
            }

            // Singular extension / multi-extension / negative extension.
            if(!rootNode&&!singularSearch&&m==ttMove&&ttHit&&te.bound!=BOUND_UPPER
                    &&depth>=8&&te.depth>=depth-3){
                const int ttScore=TranspositionTable::score_from_tt(te.score,ply);
                const int singularBeta=std::max(-MATE+1,ttScore-depth*31/16);
                const int singularDepth=(depth-1)/3;
                stackExcludedMoves[ply]=m;
                const int singularScore=search(singularDepth,ply,singularBeta-1,singularBeta,false,cutNode,allowNull);
                stackExcludedMoves[ply]=Move{};
                if(singularScore<singularBeta){
                    extension=(!pvNode&&singularScore<singularBeta-19)?2:1;
                } else if(ttScore>=beta) extension=-3;
                else if(cutNode) extension=-2;
                else if(ttScore<=alpha) extension=-1;
            }

            Undo u=board.do_move(m);
            stackMoves[ply]=m;
            stackPieceTypes[ply]=static_cast<int8_t>(movingType);
            stackCaptures[ply]=static_cast<uint8_t>(capture);
            stackReduction[ply]=reduction;
            update_accumulator(board,u,accum[ply],accum[ply+1]);
            const int childDepth=depth+extension-1;
            int score;
            if(doLmr){
                score=-search(childDepth-reduction,ply+1,-alpha-1,-alpha,false,true,allowNull);
                if(score>alpha&&reduction>0){
                    const int deeper=(score>best+37+5*childDepth)?1:0;
                    const int shallower=(score<best+childDepth)?1:0;
                    score=-search(childDepth+deeper-shallower,ply+1,-alpha-1,-alpha,false,!cutNode,allowNull);
                    if(quiet&&(score<=alpha||score>=beta)){
                        const int cb=score>=beta?std::min(204*depth,1229):-std::min(205*depth,1067);
                        for(int back:{1,2}){
                            const int at=ply-back;
                            if(at<0||!stackMoves[at]||stackPieceTypes[at]<0)continue;
                            auto& ch=continuationHistory[cont_index(side,stackPieceTypes[at],stackMoves[at].to(),movingType,m.to())];
                            ch=static_cast<int16_t>(gravity_update(ch,cb,CONT_HIST_MAX));
                        }
                    }
                }
                if(pvNode&&score>alpha&&score<beta)score=-search(childDepth,ply+1,-beta,-alpha,true,false,allowNull);
            } else {
                if(moveCount==1){
                    score=-search(childDepth,ply+1,-beta,-alpha,pvNode,false,allowNull);
                } else {
                    score=-search(childDepth,ply+1,-alpha-1,-alpha,false,!cutNode,allowNull);
                    if(pvNode&&score>alpha&&score<beta)
                        score=-search(childDepth,ply+1,-beta,-alpha,true,false,allowNull);
                }
            }
            board.undo_move(u);
            if(rootNode)rootMoveNodes[m.from()][m.to()]+=(nodes-nodesBeforeMove);
            if(should_stop())return alpha;
            if(score>best){best=score;bestMove=m;}
            if(score>alpha){
                alpha=score;
                if(rootNode){iterationBest=m;iterationBestScore=score;}
                if(alpha>=beta){
                    if(quiet){
                        update_quiet(m,ply,depth,true);
                        for(Move bad:quietsTried)update_quiet(bad,ply,depth,false);
                    } else if(capture){
                        update_capture(m,depth,true);
                    }
                    for(Move bad:capturesTried)update_capture(bad,depth,false);
                    ++stackFailHighCount[ply];
                    break;
                }
                // Alpha raise reduction: after an alpha-improving move, slightly
                // lower the remaining move-loop depth in Calvin's configured band.
                if(depth>2&&depth<12&&std::abs(score)<=MATE_BOUND)--depth;
            }
            if(m!=bestMove){
                if(capture&&captureTried<16){capturesTried.push_back(m);++captureTried;}
                else if(quiet&&quietTried<16){quietsTried.push_back(m);++quietTried;}
            }
        }
        if(moveCount==0)return singularSearch?alpha:(inCheck?-MATE+ply:0);
        Bound bound=best<=originalAlpha?BOUND_UPPER:best>=beta?BOUND_LOWER:BOUND_EXACT;
        if(bound==BOUND_UPPER&&ply>0&&stackMoves[ply-1]&&!stackCaptures[ply-1]&&!stackMoves[ply-1].promotion())
            update_quiet(stackMoves[ply-1],ply-1,depth,true);
        const bool bestIsQuiet=bestMove&&!bestMove.promotion()&&!bestMove.ep()&&!board.sq[bestMove.to()];
        if(!singularSearch&&!inCheck&&std::abs(best)<=MATE_BOUND&&bestIsQuiet
                &&!(bound==BOUND_LOWER&&uncorrectedEval>=best)
                &&!(bound==BOUND_UPPER&&uncorrectedEval<=best))
            update_correction_history(ply,depth,best,staticEval);
        if(!singularSearch&&!ttPrune)tt.store(board.key,bestMove,best,rawStaticEval,depth,bound,ply,ttPv);
        if(ply==0&&bestMove)iterationBest=bestMove;
        return best;
    }

public:
    Searcher(Board& b,TranspositionTable& t,std::atomic<bool>& s,std::atomic<bool>& p):board(b),tt(t),stop(s),pondering(p),continuationHistory(2u*6u*64u*6u*64u,0){stackPieceTypes.fill(-1);}
    NativeSearchResult run(const SearchLimits& limits, bool mainThread) {
        start = std::chrono::steady_clock::now();
        softTimeMs = limits.softTimeMs;
        hardTimeMs = limits.hardTimeMs;
        nodeLimit = limits.nodeLimit;
        hasHardDeadline = hardTimeMs >= 0 && !limits.infinite;
        if (hasHardDeadline) {
            const int64_t hardBudget = std::max<int64_t>(1, hardTimeMs - 50);
            hardDeadline = start + std::chrono::milliseconds(hardBudget);
        }
        nodes = 0;
        seldepth = 0;
        rootMoveNodes = {};
        stackMoves = {};
        stackPieceTypes.fill(-1);
        stackCaptures = {};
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
        if (rootMoves.empty()) return NativeSearchResult{};
        if (rootMoves.size()==1) { NativeSearchResult only; only.best=rootMoves.front(); return only; }

        Move best = rootMoves[0];
        int prevScore = 0;
        int completedDepth = 0;
        int alpha = -INF, beta = INF;
        int window = 12, windowExpansions = 0;
        const int maxDepth = std::clamp(limits.depth, 1, MAX_PLY);
        for (int depth = 1; depth < maxDepth && !should_stop(); ++depth) {
            // Calvin checks node and soft-time limits between completed iterations.
            if (depth > 1 && ((nodeLimit > 0 && nodes >= nodeLimit) ||
                (!limits.infinite && soft_limit_reached(depth, prevScore, best)))) break;

            int score = -INF;
            bool completed = false;
            do {
                iterationBest = Move{};
                iterationBestScore = -INF;
                score = search(depth, 0, alpha, beta, true, false, true);
                if (stop.load()) break;
                if (depth > 4 && score <= alpha) {
                    beta = (alpha + beta) / 2;
                    alpha = std::max(-INF, alpha - window);
                    window = window * 137 / 100;
                    ++windowExpansions;
                    continue;
                }
                if (depth > 4 && score >= beta) {
                    beta = std::min(INF, beta + window);
                    window = window * 135 / 100;
                    ++windowExpansions;
                    continue;
                }
                completed = true;
                break;
            } while (!stop.load());

            if (!stop.load() && completed && iterationBest) {
                // Java ThreadData has no previous best move/score during the first
                // completed iteration. The native root-move fallback is only for
                // safe bestmove output and must not count as stability evidence.
                if (completedDepth > 0) {
                    bestMoveStability = (best == iterationBest) ? bestMoveStability + 1 : 0;
                    scoreStability = std::abs(score - prevScore) <= 10 ? scoreStability + 1 : 0;
                }
                best = iterationBest;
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

                if (depth > 4) {
                    windowExpansions /= 2;
                    window = 12 + (windowExpansions >= 4 ? 6 : 0);
                    alpha = std::max(-INF, score - window);
                    beta = std::min(INF, score + window);
                }
            }
            if (stop.load() || !completed) break;
            if (std::abs(score) > MATE_BOUND) break;
        }

        NativeSearchResult result;
        result.best=best; result.depth=completedDepth; result.seldepth=seldepth;
        result.score=prevScore; result.nodes=nodes; result.time=elapsed_ms();
        result.pv=pv_line(20);
        return result;
    }
    static std::mutex& output_mutex(){static std::mutex m;return m;}
    void print_info(const SearchInfo& i){std::lock_guard<std::mutex> lock(output_mutex());std::cout<<"info depth "<<i.depth<<" seldepth "<<i.seldepth<<" score ";if(std::abs(i.score)>MATE_BOUND){int mate=(i.score>0?1:-1)*((MATE-std::abs(i.score)+1)/2);std::cout<<"mate "<<mate;}else std::cout<<"cp "<<i.score;std::cout<<" nodes "<<i.nodes<<" nps "<<(i.time>0?i.nodes*1000/i.time:0)<<" time "<<i.time<<" hashfull "<<tt.fill_permille()<<" pv";for(Move m:i.pv)std::cout<<' '<<move_to_uci(m);std::cout<<std::endl;}
};

std::mutex& output_mutex() { static std::mutex m; return m; }

class UCIEngine {
    Board board;
    TranspositionTable tt;
    int hashMb=16;
    int threads=1;
    std::atomic<bool> stop{false};
    std::atomic<bool> pondering{false};
    bool ponderEnabled=false;
    std::vector<std::unique_ptr<Board>> threadBoards;
    std::vector<std::unique_ptr<Searcher>> searchers;
    std::thread worker;
    bool quit=false;

    void finish_search(){if(worker.joinable()){stop.store(true);worker.join();}}
    void rebuild_searchers(){
        searchers.clear(); threadBoards.clear();
        threadBoards.reserve(static_cast<size_t>(threads)); searchers.reserve(static_cast<size_t>(threads));
        for(int i=0;i<threads;++i){
            threadBoards.push_back(std::make_unique<Board>(board));
            searchers.push_back(std::make_unique<Searcher>(*threadBoards.back(),tt,stop,pondering));
        }
    }
    void run_parallel(const SearchLimits& limits){
        tt.new_search();
        std::vector<NativeSearchResult> results(searchers.size());
        std::vector<std::thread> workers; workers.reserve(searchers.size());
        std::atomic<bool> startGate{false};
        for(size_t i=0;i<searchers.size();++i){
            *threadBoards[i]=board;
            workers.emplace_back([&,i]{
                while(!startGate.load(std::memory_order_acquire)) std::this_thread::yield();
                results[i]=searchers[i]->run(limits,i==0);
                // Calvin's ParallelSearcher aborts all helper searchers when
                // its main-thread iterative search returns.
                if(i==0) stop.store(true,std::memory_order_release);
            });
        }
        startGate.store(true,std::memory_order_release);
        for(auto& thread:workers) if(thread.joinable()) thread.join();
        NativeSearchResult selected{};
        uint64_t totalNodes=0;
        for(const auto& r:results){totalNodes+=r.nodes;if(r.depth>=selected.depth)selected=r;}
        (void)totalNodes;
        std::lock_guard<std::mutex> lock(output_mutex());
        std::cout<<"bestmove "<<move_to_uci(selected.best);
        if(ponderEnabled && selected.best) {
            Board child=board;
            Undo undo=child.do_move(selected.best);
            TTEntry ponderEntry{};
            if(tt.probe(child.key,ponderEntry) && ponderEntry.move) {
                Move ponderMove{}; ponderMove.v=ponderEntry.move;
                const auto legal=generate_legal(child);
                if(std::find(legal.begin(),legal.end(),ponderMove)!=legal.end())
                    std::cout<<" ponder "<<move_to_uci(ponderMove);
            }
            child.undo_move(undo);
        }
        std::cout<<std::endl;
    }
    static std::vector<std::string> split(const std::string& s){std::istringstream in(s);std::vector<std::string> v;std::string x;while(in>>x)v.push_back(x);return v;}
    void set_position(const std::vector<std::string>& t){finish_search();if(t.size()<2)return;size_t i=1;if(t[i]=="startpos"){board.set_startpos();++i;}else if(t[i]=="fen"){++i;std::string fen;int n=0;while(i<t.size()&&t[i]!="moves"&&n<6){if(n)fen+=' ';fen+=t[i++];++n;}if(!board.set_fen(fen)){std::cout<<"info string error: invalid FEN"<<std::endl;board.set_startpos();}}else return;
        if(i<t.size()&&t[i]=="moves"){++i;for(;i<t.size();++i){auto moves=generate_legal(board);std::string u=t[i];auto it=std::find_if(moves.begin(),moves.end(),[&](Move m){return move_to_uci(m)==u;});if(it==moves.end()){std::cout<<"info string illegal move in position: "<<u<<std::endl;break;}board.do_move(*it);}}
    }
    int parse_int(const std::vector<std::string>& t,size_t& i,int fallback=0){if(i+1<t.size()){try{return std::stoi(t[++i]);}catch(...){}}return fallback;}
    void go(const std::vector<std::string>& t) {
        finish_search();
        SearchLimits lim;
        int64_t wtime = -1, btime = -1, winc = 0, binc = 0;
        bool hasClocks = false;
        bool ponderCommand = false;
        for (size_t i = 1; i < t.size(); ++i) {
            if (t[i] == "depth") lim.depth = std::clamp(parse_int(t, i, MAX_PLY), 1, MAX_PLY);
            else if (t[i] == "movetime") {
                const int64_t ms = std::max<int64_t>(1, parse_int(t, i, 1));
                lim.softTimeMs = ms;
                lim.hardTimeMs = ms;
            }
            else if (t[i] == "nodes") lim.nodeLimit = static_cast<uint64_t>(std::max(1, parse_int(t, i, 1)));
            else if (t[i] == "wtime") { wtime = parse_int(t, i); hasClocks = true; }
            else if (t[i] == "btime") { btime = parse_int(t, i); hasClocks = true; }
            else if (t[i] == "winc") winc = parse_int(t, i);
            else if (t[i] == "binc") binc = parse_int(t, i);
            else if (t[i] == "infinite") lim.infinite = true;
            else if (t[i] == "ponder") ponderCommand = true;
            else if (t[i] == "searchmoves") {
                for (++i; i < t.size(); ++i) {
                    auto ms = generate_legal(board);
                    auto it = std::find_if(ms.begin(), ms.end(), [&](Move m) { return move_to_uci(m) == t[i]; });
                    if (it != ms.end()) lim.searchMoves.push_back(*it);
                }
                break;
            }
        }
        if (lim.hardTimeMs < 0 && hasClocks) {
            int64_t remaining = board.white_to_move ? wtime : btime;
            int64_t increment = board.white_to_move ? winc : binc;
            // Mirror EngineConfig defaults: TimeFactor=6, IncrementFactor=80,
            // SoftTimeFactor=66, HardTimeFactor=199. Unlike a fixed 1/30 budget,
            // this keeps the native clock allocation aligned with Calvin Java.
            if (remaining <= 0) remaining = 1000;
            increment = std::max<int64_t>(0, increment);
            const int64_t base = remaining * 6 / 100 + increment * 80 / 100;
            lim.softTimeMs = std::max<int64_t>(1, base * 66 / 100);
            lim.hardTimeMs = std::max<int64_t>(1, base * 199 / 100);
        }
        pondering.store(ponderCommand, std::memory_order_relaxed);
        stop.store(false,std::memory_order_relaxed);
        worker = std::thread([this, lim]() { run_parallel(lim); });
    }
    void set_option(const std::vector<std::string>& t){std::string name;std::string value;bool inValue=false;for(size_t i=2;i<t.size();++i){if(t[i]=="name")continue;if(t[i]=="value"){inValue=true;continue;}if(inValue){if(!value.empty())value+=' ';value+=t[i];}else{if(!name.empty())name+=' ';name+=t[i];}}
        std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        if(name=="hash"){try{hashMb=std::clamp(std::stoi(value),1,1024);tt.resize(hashMb);rebuild_searchers();}catch(...){}}
        else if(name=="threads"){try{threads=std::clamp(std::stoi(value),1,512);rebuild_searchers();}catch(...){}}
        else if(name=="uci_chess960"){UCI_CHESS960=(value=="true"||value=="1");}
        else if(name=="ponder"){ponderEnabled=(value=="true"||value=="1");}
    }
    void command(const std::string& line){auto t=split(line);if(t.empty())return;const std::string& c=t[0];
        if(c=="uci"){std::cout<<"id name Calvin 6.2.0 C++ Native Port"<<std::endl;std::cout<<"id author Native C++ port contributors"<<std::endl;std::cout<<"option name Hash type spin default 16 min 1 max 1024"<<std::endl;std::cout<<"option name Threads type spin default 1 min 1 max 512"<<std::endl;std::cout<<"option name Ponder type check default false"<<std::endl;std::cout<<"option name UCI_Chess960 type check default false"<<std::endl;std::cout<<"uciok"<<std::endl;}
        else if(c=="isready")std::cout<<"readyok"<<std::endl;
        else if(c=="ucinewgame"){finish_search();pondering.store(false,std::memory_order_relaxed);board.set_startpos();for(auto& s:searchers)s->clear_history();}
        else if(c=="position")set_position(t);
        else if(c=="go")go(t);
        else if(c=="stop")finish_search();
        else if(c=="ponderhit")pondering.store(false,std::memory_order_relaxed);
        else if(c=="setoption") {finish_search();set_option(t);}
        else if(c=="quit"){finish_search();quit=true;}
        else if(c=="perft"&&t.size()>1){finish_search();int d=std::clamp(std::stoi(t[1]),0,10);auto ms=std::chrono::steady_clock::now();uint64_t n=perft(board,d);auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-ms).count();std::cout<<"info string perft depth "<<d<<" nodes "<<n<<" time "<<elapsed<<" ms"<<std::endl;}
        else if(c=="d"){finish_search();std::cout<<"info string "<<board.fen()<<std::endl;}
        else if(c=="eval"){finish_search();Accumulator a;rebuild_accumulator(board,a);std::cout<<"info string NNUE eval "<<evaluate(board,a)<<" cp"<<std::endl;}
        else if(c=="verifyaccum"){finish_search();std::string reason;bool ok=verify_accumulator_updates(reason);std::cout<<"info string NNUE accumulator verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="verify960"){finish_search();std::string reason;bool ok=verify_chess960(reason);std::cout<<"info string Chess960 verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="help")std::cout<<"info string UCI commands: uci, isready, ucinewgame, position, go, stop, setoption, perft, d, eval, verifyaccum, verify960, quit"<<std::endl;
    }
public:
    UCIEngine() { tt.resize(hashMb); rebuild_searchers(); }
    void loop(){std::string line;while(!quit&&std::getline(std::cin,line)){command(line);}finish_search();}
};

} // namespace calvin

int main(int argc,char**argv){
    using namespace calvin;
    if(!NET.load()){std::cerr<<"Calvin: unable to load embedded or sidecar calvin1024_8b.nnue network"<<std::endl;return 2;}
    if(argc>1&&std::string(argv[1])=="--version"){std::cout<<"Calvin 6.2.0 C++ Native Port"<<std::endl;return 0;}
    UCIEngine engine;engine.loop();return 0;
}

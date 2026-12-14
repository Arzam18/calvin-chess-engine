// Calvin 6.2.0-SNAPSHOT native C++ port (source-derived implementation).
// Based on Calvin by Dan Kelsey (MIT License; see LICENSE).
// Native conversion implementation: 2026.
// This port preserves Calvin's 768x1024, 8-bucket SCReLU NNUE and UCI interface.
// Search/move-generation are native C++ implementations of the source engine's design.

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
    uint64_t ep[8]{};
    Zobrist() {
        uint64_t x = 0x6a09e667f3bcc909ULL;
        auto next = [&]() { x += 0x9e3779b97f4a7c15ULL; uint64_t z=x; z=(z^(z>>30))*0xbf58476d1ce4e5b9ULL; z=(z^(z>>27))*0x94d049bb133111ebULL; return z^(z>>31); };
        for (auto& row : piece) for (auto& v : row) v = next();
        side = next(); for (auto& v : castle) v = next(); for (auto& v : ep) v = next();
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
        white_to_move = true; rights = 15; ep = NO_SQ; halfmove = 0; fullmove = 1;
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
        white_to_move = stm == "w"; rights=0;
        if (cast.find('K')!=std::string::npos) rights|=1;
        if (cast.find('Q')!=std::string::npos) rights|=2;
        if (cast.find('k')!=std::string::npos) rights|=4;
        if (cast.find('q')!=std::string::npos) rights|=8;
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
        if (!rights) o<<'-'; else { if(rights&1)o<<'K'; if(rights&2)o<<'Q'; if(rights&4)o<<'k'; if(rights&8)o<<'q'; }
        o<<' '<<(ep==NO_SQ?"-":sq_name(ep))<<' '<<halfmove<<' '<<fullmove; return o.str();
    }

    void refresh_key() {
        key=0;
        for(int s=0;s<64;++s) if(sq[s]) key ^= Z.piece[sq[s]][s];
        if(!white_to_move) key^=Z.side;
        key ^= Z.castle[rights&15];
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
        Undo u; u.move=m; u.rights=rights; u.ep=ep; u.halfmove=halfmove; u.fullmove=fullmove; u.key=key;
        int us=white_to_move?WHITE:BLACK; int from=m.from(),to=m.to();
        u.moving=sq[from]; u.captured_sq=m.ep()?to+(us==WHITE?-8:8):to; u.captured=sq[u.captured_sq];
        sq[from]=0;
        if(m.ep()) sq[u.captured_sq]=0;
        if(m.castle()) {
            int rank=us==WHITE?0:7; bool kingSide=file_of(to)>file_of(from);
            int rookFrom=square(kingSide?7:0,rank), rookTo=square(kingSide?5:3,rank);
            sq[rookTo]=sq[rookFrom]; sq[rookFrom]=0;
        }
        int placed=m.promotion()?make_piece(m.promo_type(),us):u.moving;
        sq[to]=placed;
        if(type_of(u.moving)==KING) rights &= us==WHITE?~3:~12;
        if(from==0||to==0) rights &= ~2;
        if(from==7||to==7) rights &= ~1;
        if(from==56||to==56) rights &= ~8;
        if(from==63||to==63) rights &= ~4;
        ep=NO_SQ; if(m.flag()==DOUBLE_PUSH) ep=(from+to)/2;
        if(type_of(u.moving)==PAWN||u.captured) halfmove=0; else ++halfmove;
        if(us==BLACK) ++fullmove;
        white_to_move=!white_to_move; refresh_key(); key_history.push_back(key); return u;
    }

    Undo do_null() {
        Undo u; u.null_move=true; u.rights=rights; u.ep=ep; u.halfmove=halfmove; u.fullmove=fullmove; u.key=key;
        ep=NO_SQ; white_to_move=!white_to_move; refresh_key(); return u;
    }

    void undo_move(const Undo& u) {
        if(!u.null_move && !key_history.empty()) key_history.pop_back();
        white_to_move=!white_to_move;
        rights=u.rights; ep=u.ep; halfmove=u.halfmove; fullmove=u.fullmove; key=u.key;
        if(u.null_move) return;
        int us=white_to_move?WHITE:BLACK; int from=u.move.from(),to=u.move.to();
        sq[from]=u.moving;
        if(u.move.castle()) {
            int rank=us==WHITE?0:7; bool kingSide=file_of(to)>file_of(from);
            int rookFrom=square(kingSide?7:0,rank), rookTo=square(kingSide?5:3,rank);
            sq[rookFrom]=sq[rookTo]; sq[rookTo]=0;
        }
        sq[to]=0;
        if(u.captured) sq[u.captured_sq]=u.captured;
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

bool add_legal(Board& b, Move m, std::vector<Move>& out) {
    int us=b.white_to_move?WHITE:BLACK;
    // Castling path must be unattacked before making the move.
    if(m.castle()) {
        int rank=us==WHITE?0:7; int step=file_of(m.to())>file_of(m.from())?1:-1;
        for(int f=file_of(m.from());;f+=step) {
            if(b.attacked(square(f,rank),1-us)) return false;
            if(f==file_of(m.to())) break;
        }
    }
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
            if(!capturesOnly&&!b.in_check(us)) {
                int rank=us==WHITE?0:7, home=square(4,rank);
                if(from==home) {
                    if((b.rights&(us==WHITE?1:4)) && b.sq[square(7,rank)]==make_piece(ROOK,us) && !b.sq[square(5,rank)]&&!b.sq[square(6,rank)]) add_legal(b,Move(from,square(6,rank),CASTLING),out);
                    if((b.rights&(us==WHITE?2:8)) && b.sq[square(0,rank)]==make_piece(ROOK,us) && !b.sq[square(1,rank)]&&!b.sq[square(2,rank)]&&!b.sq[square(3,rank)]) add_legal(b,Move(from,square(2,rank),CASTLING),out);
                }
            }
            continue;
        }
        const int dirs[8][2]={{1,0},{-1,0},{0,1},{0,-1},{1,1},{1,-1},{-1,1},{-1,-1}};
        for(int di=0;di<8;++di){bool diagonal=di>=4;if(t==BISHOP&&!diagonal)continue;if(t==ROOK&&diagonal)continue;int nf=f+dirs[di][0],nr=r+dirs[di][1];while(nf>=0&&nf<8&&nr>=0&&nr<8){int to=square(nf,nr);if(!b.sq[to]){if(!capturesOnly)add_legal(b,Move(from,to),out);}else{if(colour_of(b.sq[to])==them)add_legal(b,Move(from,to),out);break;}nf+=dirs[di][0];nr+=dirs[di][1];}}
    }
    return out;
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
    ch[n++]={m.promotion()?m.promo_type():type_of(u.moving),m.to(),us,+1};
    if(u.captured)ch[n++]={type_of(u.captured),u.captured_sq,1-us,-1};
    if(m.castle()) { int rank=us==WHITE?0:7;bool ks=file_of(m.to())>file_of(m.from());int rf=square(ks?7:0,rank),rt=square(ks?5:3,rank);ch[n++]={ROOK,rf,us,-1};ch[n++]={ROOK,rt,us,+1}; }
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
    const std::array<std::string,5> fens={
        "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
        "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
        "8/2p5/3p4/1P1Pp2k/8/4K3/8/8 w - e6 0 1",
        "r3k2r/P6P/8/8/8/8/p6p/R3K2R w KQkq - 0 1",
        "r3k2r/8/8/8/8/8/8/R3K2R w KQkq - 0 1"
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
struct TTEntry { uint64_t key=0; uint16_t move=0; int16_t score=0; int16_t eval=0; int8_t depth=-1; uint8_t bound=BOUND_NONE; uint8_t age=0; uint8_t pad=0; };
class TranspositionTable {
    std::vector<TTEntry> table; uint8_t generation=0;
public:
    void resize(int mb){size_t n=std::max<size_t>(1024,(static_cast<size_t>(std::clamp(mb,1,1024))*1024*1024)/sizeof(TTEntry));table.assign(n,TTEntry{});generation=0;}
    void clear(){std::fill(table.begin(),table.end(),TTEntry{});generation=0;}
    void new_search(){++generation;}
    TTEntry* probe(uint64_t key){if(table.empty())return nullptr;TTEntry& e=table[key%table.size()];return e.bound!=BOUND_NONE&&e.key==key?&e:nullptr;}
    void store(uint64_t key,Move m,int score,int eval,int depth,Bound bound,int ply){if(table.empty())return;TTEntry& e=table[key%table.size()];if(e.key!=key||depth>=e.depth-2||e.age!=generation){e.key=key;e.move=m.v;e.score=static_cast<int16_t>(score> MATE_BOUND?score+ply:score< -MATE_BOUND?score-ply:score);e.eval=static_cast<int16_t>(std::clamp(eval,-32767,32767));e.depth=static_cast<int8_t>(std::clamp(depth,-1,MAX_PLY));e.bound=bound;e.age=generation;}}
    Move hashfull() const {return Move();}
    int fill_permille() const {
        if(table.empty()) return 0;
        size_t filled=0;
        for(size_t i=0;i<1000;++i) {
            const size_t index=(i*table.size())/1000;
            if(table[index].bound!=BOUND_NONE && table[index].age==generation) ++filled;
        }
        return static_cast<int>(filled);
    }
    size_t bytes()const{return table.size()*sizeof(TTEntry);}
    static int score_from_tt(int s,int ply){return s>MATE_BOUND?s-ply:s< -MATE_BOUND?s+ply:s;}
};

struct SearchLimits { int depth=MAX_PLY; int64_t moveTimeMs=-1; bool infinite=false; std::vector<Move> searchMoves; };
struct SearchInfo {int depth=0,seldepth=0,score=0;uint64_t nodes=0;int64_t time=0;std::vector<Move> pv;};

class Searcher {
    Board& board; TranspositionTable& tt;
    std::atomic<bool>& stop;
    std::chrono::steady_clock::time_point start,deadline;
    bool hasDeadline=false;
    uint64_t nodes=0;
    int seldepth=0;
    uint8_t age=0;
    std::array<std::array<std::array<int,64>,64>,2> history{};
    std::array<std::array<uint16_t,2>,MAX_PLY+4> killers{};
    std::array<Accumulator,MAX_PLY+4> accum{};
    Move iterationBest{};
    int iterationBestScore=-INF;
    int rootEval=0;

    bool should_stop() {
        if(stop.load(std::memory_order_relaxed))return true;
        if((nodes&1023)==0 && hasDeadline && std::chrono::steady_clock::now()>=deadline){stop.store(true,std::memory_order_relaxed);return true;}
        return false;
    }
    int elapsed_ms()const{return static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-start).count());}
    int capture_score(const Board& b,Move m)const{int cap=m.ep()?PAWN:(b.sq[m.to()]?type_of(b.sq[m.to()]):-1);if(cap<0)return 0;int attacker=type_of(b.sq[m.from()]);static constexpr int val[6]={100,320,335,500,950,20000};return 100000+val[cap]*16-val[attacker];}
    int move_score(const Board& b,Move m,Move hash,int ply)const{
        if(m.v==hash.v&&hash)return 2000000;
        if(m.promotion())return 150000+ (m.promo_type()==QUEEN?900:m.promo_type()==ROOK?500:m.promo_type()==BISHOP?330:320);
        if(m.ep()||b.sq[m.to()])return capture_score(b,m);
        if(ply<MAX_PLY){if(killers[ply][0]==m.v)return 90000;if(killers[ply][1]==m.v)return 80000;}
        return history[b.white_to_move?WHITE:BLACK][m.from()][m.to()];
    }
    void update_quiet(Move m,int ply,int depth){int side=board.white_to_move?WHITE:BLACK;int bonus=std::min(1600,depth*depth*24);int& h=history[side][m.from()][m.to()];h+=bonus-h*std::abs(bonus)/16384;if(ply<MAX_PLY&&killers[ply][0]!=m.v){killers[ply][1]=killers[ply][0];killers[ply][0]=m.v;}}
    std::vector<Move> pv_line(int maxPly){Board copy=board;std::vector<Move> pv;for(int i=0;i<maxPly;++i){TTEntry* e=tt.probe(copy.key);if(!e||!e->move)break;Move m{ };m.v=e->move;auto legal=generate_legal(copy);auto it=std::find(legal.begin(),legal.end(),m);if(it==legal.end())break;pv.push_back(m);Undo u=copy.do_move(m);(void)u;}return pv;}

    int qsearch(int alpha,int beta,int ply){
        if(should_stop())return alpha;
        ++nodes; seldepth=std::max(seldepth,ply);
        if(ply>=MAX_PLY-1)return evaluate(board,accum[ply]);
        if(ply>0&&board.drawn())return 0;
        bool check=board.in_check(); int stand=-INF;
        if(!check){stand=evaluate(board,accum[ply]);if(stand>=beta)return stand;if(stand>alpha)alpha=stand;}
        auto moves=generate_legal(board, !check);Move hash{};if(auto* e=tt.probe(board.key))hash.v=e->move;
        std::stable_sort(moves.begin(),moves.end(),[&](Move a,Move b){return move_score(board,a,hash,ply)>move_score(board,b,hash,ply);});
        int legal=0;
        for(Move m:moves){if(!check&&!m.promotion()&&!m.ep()&&!board.sq[m.to()])continue;
            Undo u=board.do_move(m);update_accumulator(board,u,accum[ply],accum[ply+1]);int score=-qsearch(-beta,-alpha,ply+1);board.undo_move(u);if(should_stop())return alpha;++legal;
            if(score>=beta)return score;
            if(score>alpha)alpha=score;
        }
        if(check&&legal==0)return -MATE+ply;
        return alpha;
    }

    int search(int depth,int ply,int alpha,int beta,bool pvNode,bool allowNull=true){
        if(should_stop())return alpha;
        ++nodes; seldepth=std::max(seldepth,ply);
        if(ply>0&&board.drawn())return 0;
        if(ply>=MAX_PLY-1)return board.in_check()?0:evaluate(board,accum[ply]);
        bool inCheck=board.in_check(); if(depth<=0&&!inCheck)return qsearch(alpha,beta,ply);if(depth<0)depth=0;
        alpha=std::max(alpha,-MATE+ply);beta=std::min(beta,MATE-ply);if(alpha>=beta)return alpha;
        int originalAlpha=alpha;Move ttMove{};TTEntry* te=tt.probe(board.key);int staticEval=0;bool ttHit=te!=nullptr;
        if(te){ttMove.v=te->move;int tts=TranspositionTable::score_from_tt(te->score,ply);if(ply>0&&te->depth>=depth){if(te->bound==BOUND_EXACT)return tts;if(te->bound==BOUND_LOWER&&tts>=beta)return tts;if(te->bound==BOUND_UPPER&&tts<=alpha)return tts;}}
        if(!inCheck){staticEval=ttHit?te->eval:evaluate(board,accum[ply]);
            if(!pvNode&&depth<=3&&staticEval-90*depth>=beta)return staticEval;
            if(!pvNode&&depth<=2&&staticEval+130*depth<=alpha)return qsearch(alpha,beta,ply);
        }
        // Null-move pruning, guarded by non-pawn material and a non-PV window.
        if(allowNull&&!pvNode&&!inCheck&&depth>=3&&beta<MATE_BOUND&&board.has_non_pawn_material(board.white_to_move?WHITE:BLACK)&&staticEval>=beta){
            Undo nu=board.do_null();accum[ply+1]=accum[ply];int r=2+depth/4+std::min(2,std::max(0,(staticEval-beta)/250));int score=-search(depth-1-r,ply+1,-beta,-beta+1,false,false);board.undo_move(nu);if(score>=beta)return score;
        }
        auto moves=generate_legal(board);if(moves.empty())return inCheck?-MATE+ply:0;
        std::stable_sort(moves.begin(),moves.end(),[&](Move a,Move b){return move_score(board,a,ttMove,ply)>move_score(board,b,ttMove,ply);});
        int best=-INF,moveCount=0;Move bestMove{};int quietTried=0;
        for(Move m:moves){
            bool capture=m.ep()||board.sq[m.to()]!=0;bool quiet=!capture&&!m.promotion()&&!m.castle();
            Undo u=board.do_move(m);update_accumulator(board,u,accum[ply],accum[ply+1]);
            int childDepth=depth-1;bool givesCheck=board.in_check();if(givesCheck)++childDepth;
            int score;
            if(moveCount==0)score=-search(childDepth,ply+1,-beta,-alpha,pvNode);
            else {
                int reduction=0;if(depth>=3&&moveCount>=3&&quiet&&!inCheck&&!givesCheck)reduction=static_cast<int>(std::log(depth)*std::log(moveCount+1)/2.15);reduction=std::clamp(reduction,0,std::max(0,childDepth-1));
                score=-search(childDepth-reduction,ply+1,-alpha-1,-alpha,false);
                if(score>alpha&&reduction>0)score=-search(childDepth,ply+1,-alpha-1,-alpha,false);
                if(score>alpha&&score<beta)score=-search(childDepth,ply+1,-beta,-alpha,pvNode);
            }
            board.undo_move(u);if(should_stop())return alpha;++moveCount;
            if(score>best){best=score;bestMove=m;}
            if(score>alpha){alpha=score;if(ply==0){iterationBest=m;iterationBestScore=score;} }
            if(alpha>=beta){if(quiet)update_quiet(m,ply,depth);break;}
            if(quiet)++quietTried;
        }
        Bound bound=best<=originalAlpha?BOUND_UPPER:best>=beta?BOUND_LOWER:BOUND_EXACT;
        tt.store(board.key,bestMove,best,staticEval,depth,bound,ply);
        if(ply==0&&bestMove)iterationBest=bestMove;
        return best;
    }

public:
    Searcher(Board& b,TranspositionTable& t,std::atomic<bool>& s):board(b),tt(t),stop(s){}
    Move run(const SearchLimits& limits) {
        start=std::chrono::steady_clock::now();hasDeadline=limits.moveTimeMs>=0;if(hasDeadline)deadline=start+std::chrono::milliseconds(limits.moveTimeMs);
        nodes=0;seldepth=0;history={};killers={};tt.new_search();rebuild_accumulator(board,accum[0]);rootEval=evaluate(board,accum[0]);
        auto rootMoves=generate_legal(board);if(!limits.searchMoves.empty()){rootMoves.erase(std::remove_if(rootMoves.begin(),rootMoves.end(),[&](Move m){return std::find(limits.searchMoves.begin(),limits.searchMoves.end(),m)==limits.searchMoves.end();}),rootMoves.end());}
        if(rootMoves.empty())return Move{};
        Move best=rootMoves[0];int prevScore=0;int maxDepth=std::clamp(limits.depth,1,MAX_PLY);
        for(int depth=1;depth<=maxDepth&&!should_stop();++depth){
            iterationBest=best;iterationBestScore=-INF;int window=depth>=4?35:INF;int alpha=depth>=4?std::max(-INF,prevScore-window):-INF;int beta=depth>=4?std::min(INF,prevScore+window):INF;
            int score=search(depth,0,alpha,beta,true);
            if(!stop.load()&&(score<=alpha||score>=beta)){score=search(depth,0,-INF,INF,true);}
            if(!stop.load()&&iterationBest){best=iterationBest;prevScore=score;SearchInfo info;info.depth=depth;info.seldepth=seldepth;info.score=score;info.nodes=nodes;info.time=elapsed_ms();info.pv=pv_line(20);print_info(info);}
            if(std::abs(score)>MATE_BOUND)break;
            if(!limits.infinite&&depth>=maxDepth)break;
            if(hasDeadline&&std::chrono::steady_clock::now()>=deadline)break;
        }
        std::lock_guard<std::mutex> lock(output_mutex());std::cout<<"bestmove "<<move_to_uci(best)<<std::endl;return best;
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
    std::thread worker;
    bool quit=false;

    void finish_search(){if(worker.joinable()){stop.store(true);worker.join();}}
    static std::vector<std::string> split(const std::string& s){std::istringstream in(s);std::vector<std::string> v;std::string x;while(in>>x)v.push_back(x);return v;}
    void set_position(const std::vector<std::string>& t){finish_search();if(t.size()<2)return;size_t i=1;if(t[i]=="startpos"){board.set_startpos();++i;}else if(t[i]=="fen"){++i;std::string fen;int n=0;while(i<t.size()&&t[i]!="moves"&&n<6){if(n)fen+=' ';fen+=t[i++];++n;}if(!board.set_fen(fen)){std::cout<<"info string error: invalid FEN"<<std::endl;board.set_startpos();}}else return;
        if(i<t.size()&&t[i]=="moves"){++i;for(;i<t.size();++i){auto moves=generate_legal(board);std::string u=t[i];auto it=std::find_if(moves.begin(),moves.end(),[&](Move m){return move_to_uci(m)==u;});if(it==moves.end()){std::cout<<"info string illegal move in position: "<<u<<std::endl;break;}board.do_move(*it);}}
    }
    int parse_int(const std::vector<std::string>& t,size_t& i,int fallback=0){if(i+1<t.size()){try{return std::stoi(t[++i]);}catch(...){}}return fallback;}
    void go(const std::vector<std::string>& t){finish_search();SearchLimits lim;lim.depth=MAX_PLY;lim.moveTimeMs=-1;int64_t wtime=-1,btime=-1,winc=0,binc=0;int movestogo=30;bool hasClocks=false;
        for(size_t i=1;i<t.size();++i){if(t[i]=="depth")lim.depth=std::clamp(parse_int(t,i,MAX_PLY),1,MAX_PLY);else if(t[i]=="movetime")lim.moveTimeMs=std::max(1,parse_int(t,i,1));else if(t[i]=="wtime"){wtime=parse_int(t,i);hasClocks=true;}else if(t[i]=="btime"){btime=parse_int(t,i);hasClocks=true;}else if(t[i]=="winc")winc=parse_int(t,i);else if(t[i]=="binc")binc=parse_int(t,i);else if(t[i]=="movestogo")movestogo=std::max(1,parse_int(t,i,30));else if(t[i]=="infinite"||t[i]=="ponder")lim.infinite=true;else if(t[i]=="searchmoves"){for(++i;i<t.size();++i){auto ms=generate_legal(board);auto it=std::find_if(ms.begin(),ms.end(),[&](Move m){return move_to_uci(m)==t[i];});if(it!=ms.end())lim.searchMoves.push_back(*it);}break;}}
        if(lim.moveTimeMs<0&&hasClocks){int64_t left=board.white_to_move?wtime:btime,inc=board.white_to_move?winc:binc;if(left>=0){int64_t budget=left/std::max(1,movestogo)+inc*4/5;budget=std::clamp<int64_t>(budget,1,std::max<int64_t>(1,left/3));lim.moveTimeMs=budget;}}
        stop.store(false);worker=std::thread([this,lim](){Searcher s(board,tt,stop);s.run(lim);});
    }
    void set_option(const std::vector<std::string>& t){std::string name;std::string value;bool inValue=false;for(size_t i=2;i<t.size();++i){if(t[i]=="name")continue;if(t[i]=="value"){inValue=true;continue;}if(inValue){if(!value.empty())value+=' ';value+=t[i];}else{if(!name.empty())name+=' ';name+=t[i];}}
        std::transform(name.begin(),name.end(),name.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});
        if(name=="hash"){try{hashMb=std::clamp(std::stoi(value),1,1024);tt.resize(hashMb);}catch(...){}}
        else if(name=="threads"){threads=1;if(value!="1")std::cout<<"info string this native port currently supports Threads=1"<<std::endl;}
    }
    void command(const std::string& line){auto t=split(line);if(t.empty())return;const std::string& c=t[0];
        if(c=="uci"){std::cout<<"id name Calvin 6.2.0 C++ Native Port"<<std::endl;std::cout<<"id author Native C++ port contributors"<<std::endl;std::cout<<"option name Hash type spin default 16 min 1 max 1024"<<std::endl;std::cout<<"option name Threads type spin default 1 min 1 max 1"<<std::endl;std::cout<<"uciok"<<std::endl;}
        else if(c=="isready")std::cout<<"readyok"<<std::endl;
        else if(c=="ucinewgame"){finish_search();board.set_startpos();tt.clear();}
        else if(c=="position")set_position(t);
        else if(c=="go")go(t);
        else if(c=="stop")finish_search();
        else if(c=="setoption") {finish_search();set_option(t);}
        else if(c=="quit"){finish_search();quit=true;}
        else if(c=="perft"&&t.size()>1){finish_search();int d=std::clamp(std::stoi(t[1]),0,10);auto ms=std::chrono::steady_clock::now();uint64_t n=perft(board,d);auto elapsed=std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now()-ms).count();std::cout<<"info string perft depth "<<d<<" nodes "<<n<<" time "<<elapsed<<" ms"<<std::endl;}
        else if(c=="d"){finish_search();std::cout<<"info string "<<board.fen()<<std::endl;}
        else if(c=="eval"){finish_search();Accumulator a;rebuild_accumulator(board,a);std::cout<<"info string NNUE eval "<<evaluate(board,a)<<" cp"<<std::endl;}
        else if(c=="verifyaccum"){finish_search();std::string reason;bool ok=verify_accumulator_updates(reason);std::cout<<"info string NNUE accumulator verification "<<(ok?"PASS: ":"FAIL: ")<<reason<<std::endl;}
        else if(c=="help")std::cout<<"info string UCI commands: uci, isready, ucinewgame, position, go, stop, setoption, perft, d, eval, verifyaccum, quit"<<std::endl;
    }
public:
    UCIEngine(){tt.resize(hashMb);}
    void loop(){std::string line;while(!quit&&std::getline(std::cin,line)){command(line);}finish_search();}
};

} // namespace calvin

int main(int argc,char**argv){
    using namespace calvin;
    if(!NET.load()){std::cerr<<"Calvin: unable to load embedded or sidecar calvin1024_8b.nnue network"<<std::endl;return 2;}
    if(argc>1&&std::string(argv[1])=="--version"){std::cout<<"Calvin 6.2.0 C++ Native Port (NNUE embedded)"<<std::endl;return 0;}
    UCIEngine engine;engine.loop();return 0;
}

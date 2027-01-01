#include <iostream>
#include <cstdint>
#include <vector>
#include <sstream>
#include <cctype>
#include <unordered_map>
#include <stdexcept>
#include <random>
#include <algorithm>
#include <string>
#include <atomic>
#include <thread>
#include <mutex>
#include <chrono>
#include <iomanip>
#include <cmath>

using namespace std;

// Shared only for search cancellation and serialized UCI output.
atomic<bool> stopRequested{false};
// Absolute steady-clock deadline in nanoseconds; 0 means no deadline.
atomic<int64_t> searchDeadlineNs{0};
mutex uciOutputMutex;

bool searchShouldStop() {
    if (stopRequested.load(memory_order_relaxed)) {
        return true;
    }

    const int64_t deadline = searchDeadlineNs.load(memory_order_relaxed);
    if (deadline != 0) {
        const int64_t now = chrono::duration_cast<chrono::nanoseconds>(
            chrono::steady_clock::now().time_since_epoch()
        ).count();

        if (now >= deadline) {
            stopRequested.store(true, memory_order_relaxed);
            return true;
        }
    }

    return false;
}

void uciPrint(const string& message) {
    lock_guard<mutex> lock(uciOutputMutex);
    cout << message << endl;
}

using Bitboard = uint64_t;

//masking
const Bitboard FILE_A = 0x0101010101010101ULL;
const Bitboard FILE_B = 0x0202020202020202ULL;
const Bitboard FILE_G = 0x4040404040404040ULL;
const Bitboard FILE_H = 0x8080808080808080ULL;

enum Color { WHITE, BLACK };

enum PieceType {
    PAWN, KNIGHT, BISHOP, ROOK, QUEEN, KING
};

// Explicit Move Types
enum MoveType { NORMAL, CASTLE_KING, CASTLE_QUEEN, EN_PASSANT };

// Bit-mask values for Castling Rights
const int WHITE_OO  = 1; // 0001
const int WHITE_OOO = 2; // 0010
const int BLACK_OO  = 4; // 0100
const int BLACK_OOO = 8; // 1000

enum Square
{
    A1, B1, C1, D1, E1, F1, G1, H1,
    A2, B2, C2, D2, E2, F2, G2, H2,
    A3, B3, C3, D3, E3, F3, G3, H3,
    A4, B4, C4, D4, E4, F4, G4, H4,
    A5, B5, C5, D5, E5, F5, G5, H5,
    A6, B6, C6, D6, E6, F6, G6, H6,
    A7, B7, C7, D7, E7, F7, G7, H7,
    A8, B8, C8, D8, E8, F8, G8, H8,
    SQ_NONE 
};

struct Position {
    Bitboard whitePawns = 0;
    Bitboard whiteKnights = 0;
    Bitboard whiteBishops = 0;
    Bitboard whiteRooks = 0;
    Bitboard whiteQueens = 0;
    Bitboard whiteKing = 0;

    Bitboard blackPawns = 0;
    Bitboard blackKnights = 0;
    Bitboard blackBishops = 0;
    Bitboard blackRooks = 0;
    Bitboard blackQueens = 0;
    Bitboard blackKing = 0;

    Bitboard whitePieces = 0;
    Bitboard blackPieces = 0;
    Bitboard occupied = 0;

    int castlingRights = 15; // 15 represents all rights active (1111 in binary)
    Square epSquare = SQ_NONE;

    int halfmoveClock = 0;
    int fullmoveNumber = 1;

    uint64_t zobristKey = 0;
};

// Forward declarations for attack generators
Bitboard knightAttacks(Bitboard knights);
Bitboard kingAttacks(Bitboard king);
Bitboard whitePawnAttacks(Bitboard pawns);
Bitboard blackPawnAttacks(Bitboard pawns);
Bitboard bishopAttacks(Square sq, Bitboard occupied);
Bitboard rookAttacks(Square sq, Bitboard occupied);
Bitboard queenAttacks(Square sq, Bitboard occupied);

inline int popLeastSignificantBit(Bitboard& bb) {
    if (bb == 0) return -1;
    int index = __builtin_ctzll(bb); 
    bb &= bb - 1; // Clears the lowest bit
    return index;
}
struct Move {
    Square from;
    Square to;

    int piece;
    int capturedPiece;

    MoveType type = NORMAL;

    // -1 means no promotion.
    int promotionPiece = -1;

    // State required for undo.
    int prevCastlingRights = 15;
    Square prevEpSquare = SQ_NONE;

    int prevHalfmoveClock = 0;
    int prevFullmoveNumber = 1;

    uint64_t prevZobristKey = 0;
};

// ============================================
// ZOBRIST HASHING
// ============================================

struct ZobristKeys {

    // [color][piece][square]
    uint64_t piece[2][6][64]{};

    // Castling rights: 0-15
    uint64_t castling[16]{};

    // En passant target square
    uint64_t enPassant[64]{};

    // Side to move
    uint64_t sideToMove = 0;

    ZobristKeys() {

        // Fixed seed ensures reproducible hashes.
        mt19937_64 rng(0x123456789ABCDEFULL);

        for (int color = 0; color < 2; color++) {
            for (int pieceType = 0; pieceType < 6; pieceType++) {
                for (int square = 0; square < 64; square++) {
                    piece[color][pieceType][square] = rng();
                }
            }
        }

        for (int i = 0; i < 16; i++) {
            castling[i] = rng();
        }

        for (int i = 0; i < 64; i++) {
            enPassant[i] = rng();
        }

        sideToMove = rng();
    }
};


// Initialize once and reuse throughout the engine.
const ZobristKeys& zobristKeys() {
    static const ZobristKeys keys;
    return keys;
}


// ============================================
// CALCULATE HASH FROM COMPLETE POSITION
// ============================================

uint64_t computeZobristHash(
    const Position& pos,
    Color side
) {

    const auto& z = zobristKeys();

    uint64_t hash = 0;

    const Bitboard* boards[2][6] = {

        {
            &pos.whitePawns,
            &pos.whiteKnights,
            &pos.whiteBishops,
            &pos.whiteRooks,
            &pos.whiteQueens,
            &pos.whiteKing
        },

        {
            &pos.blackPawns,
            &pos.blackKnights,
            &pos.blackBishops,
            &pos.blackRooks,
            &pos.blackQueens,
            &pos.blackKing
        }
    };

    // Hash every piece on every occupied square.
    for (int color = 0; color < 2; color++) {

        for (int piece = 0; piece < 6; piece++) {

            Bitboard bb = *boards[color][piece];

            while (bb) {

                int square = __builtin_ctzll(bb);

                hash ^= z.piece[color][piece][square];

                bb &= bb - 1;
            }
        }
    }

    // Castling rights.
    hash ^= z.castling[pos.castlingRights];

    // En passant.
    if (pos.epSquare != SQ_NONE) {
        hash ^= z.enPassant[static_cast<int>(pos.epSquare)];
    }

    // Black to move.
    if (side == BLACK) {
        hash ^= z.sideToMove;
    }

    return hash;
}



// Helper functions
Position createStartingPosition(){
    Position pos{};
    // White pieces
    pos.whiteKing = 1ULL << E1;
    pos.whiteQueens = 1ULL << D1;
    pos.whiteRooks = (1ULL << A1) | (1ULL << H1);
    pos.whiteKnights = (1ULL << B1) | (1ULL << G1);
    pos.whiteBishops = (1ULL << C1) | (1ULL << F1);
    pos.whitePawns = 0;
    for (int sq = A2; sq <= H2; sq++)
    {
        pos.whitePawns |= 1ULL << sq;
    }
    
    // Black pieces
    pos.blackKing = 1ULL << E8;
    pos.blackQueens = 1ULL << D8;
    pos.blackRooks = (1ULL << A8) | (1ULL << H8);
    pos.blackKnights = (1ULL << B8) | (1ULL << G8);
    pos.blackBishops = (1ULL << C8) | (1ULL << F8);
    
    pos.blackPawns = 0;
    for (int sq = A7; sq <= H7; sq++)
    {
        pos.blackPawns |= 1ULL << sq;
    }
    
    pos.whitePieces =
    pos.whitePawns |
    pos.whiteKnights |
    pos.whiteBishops |
    pos.whiteRooks |
    pos.whiteQueens |
    pos.whiteKing;
    
    pos.blackPieces =
    pos.blackPawns |
    pos.blackKnights |
    pos.blackBishops |
    pos.blackRooks |
    pos.blackQueens |
    pos.blackKing;
    
    pos.occupied = pos.whitePieces | pos.blackPieces;

    pos.zobristKey = computeZobristHash(pos, WHITE);
    return pos;
}

void updateOccupancy(Position& pos){
    pos.whitePieces =
    pos.whitePawns |
    pos.whiteKnights |
    pos.whiteBishops |
    pos.whiteRooks |
    pos.whiteQueens |
    pos.whiteKing;
    
    pos.blackPieces =
    pos.blackPawns |
    pos.blackKnights |
    pos.blackBishops |
    pos.blackRooks |
    pos.blackQueens |
    pos.blackKing;
    
    pos.occupied = pos.whitePieces | pos.blackPieces;
}


bool parseFEN(
    Position& pos,
    const string& fen,
    Color& sideToMove
) {
    stringstream ss(fen);

    string placement, side, castle, ep;
    string halfmove, fullmove, extra;

    if (!(ss >> placement >> side >> castle >> ep
             >> halfmove >> fullmove)) {
        return false;
    }

    if (ss >> extra) return false;

    Position temp{};

    // 1. Side to move
    if (side == "w") {
        sideToMove = WHITE;
    } else if (side == "b") {
        sideToMove = BLACK;
    } else {
        return false;
    }

    // 2. Piece placement
    int rank = 7;
    int file = 0;

    for (char c : placement) {
        if (c == '/') {
            if (file != 8 || rank == 0)
                return false;

            rank--;
            file = 0;
            continue;
        }

        if (c >= '1' && c <= '8') {
            file += c - '0';

            if (file > 8)
                return false;

            continue;
        }

        if (file >= 8)
            return false;

        Square sq = static_cast<Square>(
            rank * 8 + file
        );

        Bitboard mask = 1ULL << sq;

        switch (c) {
            case 'P': temp.whitePawns |= mask; break;
            case 'N': temp.whiteKnights |= mask; break;
            case 'B': temp.whiteBishops |= mask; break;
            case 'R': temp.whiteRooks |= mask; break;
            case 'Q': temp.whiteQueens |= mask; break;
            case 'K': temp.whiteKing |= mask; break;

            case 'p': temp.blackPawns |= mask; break;
            case 'n': temp.blackKnights |= mask; break;
            case 'b': temp.blackBishops |= mask; break;
            case 'r': temp.blackRooks |= mask; break;
            case 'q': temp.blackQueens |= mask; break;
            case 'k': temp.blackKing |= mask; break;

            default:
                return false;
        }

        file++;
    }

    if (rank != 0 || file != 8)
        return false;

    updateOccupancy(temp);

    // 3. Exactly one king per side
    if (__builtin_popcountll(temp.whiteKing) != 1 ||
        __builtin_popcountll(temp.blackKing) != 1) {
        return false;
    }

    // 4. No overlapping pieces
    Bitboard allPieces = 0;

    Bitboard pieceBoards[] = {
        temp.whitePawns, temp.whiteKnights,
        temp.whiteBishops, temp.whiteRooks,
        temp.whiteQueens, temp.whiteKing,
        temp.blackPawns, temp.blackKnights,
        temp.blackBishops, temp.blackRooks,
        temp.blackQueens, temp.blackKing
    };

    for (Bitboard bb : pieceBoards) {
        if (allPieces & bb)
            return false;

        allPieces |= bb;
    }

    // 5. Pawns cannot occupy first or eighth rank
    const Bitboard RANK_1 = 0x00000000000000FFULL;
    const Bitboard RANK_8 = 0xFF00000000000000ULL;

    Bitboard allPawns =
        temp.whitePawns | temp.blackPawns;

    if (allPawns & (RANK_1 | RANK_8))
        return false;

    // 6. Castling rights
    temp.castlingRights = 0;

    if (castle != "-") {
        for (char c : castle) {
            int right = 0;

            switch (c) {
                case 'K': right = WHITE_OO; break;
                case 'Q': right = WHITE_OOO; break;
                case 'k': right = BLACK_OO; break;
                case 'q': right = BLACK_OOO; break;
                default: return false;
            }

            if (temp.castlingRights & right)
                return false; // Duplicate right

            temp.castlingRights |= right;
        }
    }

    // Castling rights must agree with piece placement.
    if ((temp.castlingRights & WHITE_OO) &&
        (!(temp.whiteKing & (1ULL << E1)) ||
         !(temp.whiteRooks & (1ULL << H1))))
        return false;

    if ((temp.castlingRights & WHITE_OOO) &&
        (!(temp.whiteKing & (1ULL << E1)) ||
         !(temp.whiteRooks & (1ULL << A1))))
        return false;

    if ((temp.castlingRights & BLACK_OO) &&
        (!(temp.blackKing & (1ULL << E8)) ||
         !(temp.blackRooks & (1ULL << H8))))
        return false;

    if ((temp.castlingRights & BLACK_OOO) &&
        (!(temp.blackKing & (1ULL << E8)) ||
         !(temp.blackRooks & (1ULL << A8))))
        return false;

    // 7. En-passant square
    temp.epSquare = SQ_NONE;

    if (ep != "-") {
        if (ep.size() != 2 ||
            ep[0] < 'a' || ep[0] > 'h' ||
            ep[1] < '1' || ep[1] > '8') {
            return false;
        }

        int f = ep[0] - 'a';
        int r = ep[1] - '1';

        // White to move: target must be on rank 6.
        // Black to move: target must be on rank 3.
        if ((sideToMove == WHITE && r != 5) ||
            (sideToMove == BLACK && r != 2)) {
            return false;
        }

        Square target = static_cast<Square>(r * 8 + f);
        Bitboard targetBB = 1ULL << target;

        if (temp.occupied & targetBB)
            return false;

        if (sideToMove == WHITE) {
            // Black pawn must be immediately behind target.
            if (!(temp.blackPawns & (1ULL << (target - 8))))
                return false;

            // Its original square must now be empty.
            if (temp.occupied & (1ULL << (target + 8)))
                return false;
        } else {
            if (!(temp.whitePawns & (1ULL << (target + 8))))
                return false;

            if (temp.occupied & (1ULL << (target - 8)))
                return false;
        }

        temp.epSquare = target;
    }

    // 8. Move counters
    try {
        size_t used1 = 0;
        size_t used2 = 0;

        int hm = stoi(halfmove, &used1);
        int fm = stoi(fullmove, &used2);

        if (used1 != halfmove.size() ||
            used2 != fullmove.size() ||
            hm < 0 || fm < 1) {
            return false;
        }

        temp.halfmoveClock = hm;
        temp.fullmoveNumber = fm;
    }
    catch (...) {
        return false;
    }

    pos = temp;

    pos.zobristKey = computeZobristHash(
        pos,
        sideToMove
    );

    return true;
}

int getPieceAtSquare(const Position& pos, Square sq, Color side) {
    Bitboard mask = 1ULL << sq;
    if (side == WHITE) {
        if (pos.whitePawns & mask)   return PAWN;
        if (pos.whiteKnights & mask) return KNIGHT;
        if (pos.whiteBishops & mask) return BISHOP;
        if (pos.whiteRooks & mask)   return ROOK;
        if (pos.whiteQueens & mask)  return QUEEN;
        if (pos.whiteKing & mask)    return KING;
    } else {
        if (pos.blackPawns & mask)   return PAWN;
        if (pos.blackKnights & mask) return KNIGHT;
        if (pos.blackBishops & mask) return BISHOP;
        if (pos.blackRooks & mask)   return ROOK;
        if (pos.blackQueens & mask)  return QUEEN;
        if (pos.blackKing & mask)    return KING;
    }
    return -1; // No piece found
}

// Main version: allows custom occupancy
bool isSquareAttacked(
    const Position& pos,
    Square sq,
    Color attackerColor,
    Bitboard occupied
) {
    Bitboard target = 1ULL << sq;

    if (attackerColor == WHITE) {
        Bitboard attackers = 0;
        attackers |= (target >> 7) & ~FILE_A;
        attackers |= (target >> 9) & ~FILE_H;

        if (attackers & pos.whitePawns) return true;
        if (knightAttacks(target) & pos.whiteKnights) return true;
        if (kingAttacks(target) & pos.whiteKing) return true;

        if (bishopAttacks(sq, occupied) &
            (pos.whiteBishops | pos.whiteQueens)) return true;

        if (rookAttacks(sq, occupied) &
            (pos.whiteRooks | pos.whiteQueens)) return true;
    }
    else {
        Bitboard attackers = 0;
        attackers |= (target << 9) & ~FILE_A;
        attackers |= (target << 7) & ~FILE_H;

        if (attackers & pos.blackPawns) return true;
        if (knightAttacks(target) & pos.blackKnights) return true;
        if (kingAttacks(target) & pos.blackKing) return true;

        if (bishopAttacks(sq, occupied) &
            (pos.blackBishops | pos.blackQueens)) return true;

        if (rookAttacks(sq, occupied) &
            (pos.blackRooks | pos.blackQueens)) return true;
    }

    return false;
}

// Wrapper: uses the position's normal occupancy
bool isSquareAttacked(
    const Position& pos,
    Square sq,
    Color attackerColor
) {
    return isSquareAttacked(
        pos, sq, attackerColor, pos.occupied
    );
}

void addPawnMove(
    vector<Move>& moves,
    Square from,
    Square to,
    int capturedPiece,
    MoveType type = NORMAL
) {
    int destinationRank = static_cast<int>(to) / 8;

    bool promotion =
        destinationRank == 0 ||
        destinationRank == 7;

    if (!promotion) {
        moves.push_back({
            from, to, PAWN, capturedPiece, type
        });
        return;
    }

    // Four possible promotion choices.
    for (int piece : {QUEEN, ROOK, BISHOP, KNIGHT}) {
        Move m{from, to, PAWN, capturedPiece, type};
        m.promotionPiece = piece;

        moves.push_back(m);
    }
}



vector<Move> generateMoves(const Position& pos, Color side) {
    vector<Move> moveList;

    Color enemy = (side == WHITE) ? BLACK : WHITE;

    Bitboard friendly =
        (side == WHITE) ? pos.whitePieces : pos.blackPieces;

    Bitboard enemyPieces =
        (side == WHITE) ? pos.blackPieces : pos.whitePieces;

    Bitboard enemyKing =
        (side == WHITE) ? pos.blackKing : pos.whiteKing;

    // Never generate a move that captures the enemy king.
    Bitboard validTargets = ~friendly & ~enemyKing;

    // 1. KNIGHTS
    Bitboard knights =
        (side == WHITE) ? pos.whiteKnights : pos.blackKnights;

    while (knights) {
        Square from =
            static_cast<Square>(popLeastSignificantBit(knights));

        Bitboard targets =
            knightAttacks(1ULL << from) & validTargets;

        while (targets) {
            Square to =
                static_cast<Square>(popLeastSignificantBit(targets));

            int captured = -1;

            if (enemyPieces & (1ULL << to)) {
                captured = getPieceAtSquare(pos, to, enemy);
            }

            moveList.push_back({
                from, to, KNIGHT, captured
            });
        }
    }

    // 2. BISHOPS, ROOKS AND QUEENS
    auto generateSliding = [&](Bitboard pieces,
                               PieceType type,
                               Bitboard (*attackFunc)(Square, Bitboard)) {
        while (pieces) {
            Square from =
                static_cast<Square>(popLeastSignificantBit(pieces));

            Bitboard targets =
                attackFunc(from, pos.occupied) & validTargets;

            while (targets) {
                Square to =
                    static_cast<Square>(popLeastSignificantBit(targets));

                int captured = -1;

                if (enemyPieces & (1ULL << to)) {
                    captured = getPieceAtSquare(pos, to, enemy);
                }

                moveList.push_back({
                    from, to, type, captured
                });
            }
        }
    };

    generateSliding(
        (side == WHITE) ? pos.whiteBishops : pos.blackBishops,
        BISHOP, bishopAttacks
    );

    generateSliding(
        (side == WHITE) ? pos.whiteRooks : pos.blackRooks,
        ROOK, rookAttacks
    );

    generateSliding(
        (side == WHITE) ? pos.whiteQueens : pos.blackQueens,
        QUEEN, queenAttacks
    );

    // 3. KING
    Bitboard king =
        (side == WHITE) ? pos.whiteKing : pos.blackKing;

    if (king) {
        Square from =
            static_cast<Square>(popLeastSignificantBit(king));

        Bitboard targets =
            kingAttacks(1ULL << from) & validTargets;

        while (targets) {
            Square to =
                static_cast<Square>(popLeastSignificantBit(targets));

            int captured = -1;

            if (enemyPieces & (1ULL << to)) {
                captured = getPieceAtSquare(pos, to, enemy);
            }

            moveList.push_back({
                from, to, KING, captured
            });
        }
    }

    // 4. CASTLING
    // Only generate castling when the king is actually on its home square.

    if (side == WHITE &&
        (pos.whiteKing & (1ULL << E1))) {

        Bitboard withoutKing =
            pos.occupied & ~(1ULL << E1);

        // Kingside
        if ((pos.castlingRights & WHITE_OO) &&
            (pos.whiteRooks & (1ULL << H1)) &&
            !(pos.occupied & ((1ULL << F1) | (1ULL << G1))) &&
            !isSquareAttacked(pos, E1, BLACK) &&
            !isSquareAttacked(pos, F1, BLACK, withoutKing)) {

            // Check destination in the final castled occupancy.
            Bitboard finalOcc =
                pos.occupied &
                ~(1ULL << E1) &
                ~(1ULL << H1);

            finalOcc |= (1ULL << F1) | (1ULL << G1);

            if (!isSquareAttacked(pos, G1, BLACK, finalOcc)) {
                moveList.push_back({
                    E1, G1, KING, -1, CASTLE_KING
                });
            }
        }

        // Queenside
        if ((pos.castlingRights & WHITE_OOO) &&
            (pos.whiteRooks & (1ULL << A1)) &&
            !(pos.occupied &
              ((1ULL << D1) | (1ULL << C1) | (1ULL << B1))) &&
            !isSquareAttacked(pos, E1, BLACK) &&
            !isSquareAttacked(pos, D1, BLACK, withoutKing)) {

            Bitboard finalOcc =
    pos.occupied &
    ~(1ULL << E1) &
    ~(1ULL << A1);

finalOcc |= (1ULL << D1) | (1ULL << C1);

            if (!isSquareAttacked(pos, C1, BLACK, finalOcc)) {
                moveList.push_back({
                    E1, C1, KING, -1, CASTLE_QUEEN
                });
            }
        }
    }

    if (side == BLACK &&
        (pos.blackKing & (1ULL << E8))) {

        Bitboard withoutKing =
            pos.occupied & ~(1ULL << E8);

        // Kingside
        if ((pos.castlingRights & BLACK_OO) &&
            (pos.blackRooks & (1ULL << H8)) &&
            !(pos.occupied & ((1ULL << F8) | (1ULL << G8))) &&
            !isSquareAttacked(pos, E8, WHITE) &&
            !isSquareAttacked(pos, F8, WHITE, withoutKing)) {

            Bitboard finalOcc =
    pos.occupied &
    ~(1ULL << E8) &
    ~(1ULL << H8);

finalOcc |= (1ULL << F8) | (1ULL << G8);

            if (!isSquareAttacked(pos, G8, WHITE, finalOcc)) {
                moveList.push_back({
                    E8, G8, KING, -1, CASTLE_KING
                });
            }
        }

        // Queenside
        if ((pos.castlingRights & BLACK_OOO) &&
            (pos.blackRooks & (1ULL << A8)) &&
            !(pos.occupied &
              ((1ULL << D8) | (1ULL << C8) | (1ULL << B8))) &&
            !isSquareAttacked(pos, E8, WHITE) &&
            !isSquareAttacked(pos, D8, WHITE, withoutKing)) {

            Bitboard finalOcc =
    pos.occupied &
    ~(1ULL << E8) &
    ~(1ULL << A8);

finalOcc |= (1ULL << D8) | (1ULL << C8);

            if (!isSquareAttacked(pos, C8, WHITE, finalOcc)) {
                moveList.push_back({
                    E8, C8, KING, -1, CASTLE_QUEEN
                });
            }
        }
    }

    // 5. PAWNS
    Bitboard pawns =
        (side == WHITE) ? pos.whitePawns : pos.blackPawns;

    while (pawns) {
        Square from =
            static_cast<Square>(popLeastSignificantBit(pawns));

        int rank = static_cast<int>(from) / 8;

        if (side == WHITE) {

            // White moves towards increasing square indices.
            if (rank < 7) {
                Square to =
                    static_cast<Square>(from + 8);

                if (!(pos.occupied & (1ULL << to))) {
                    addPawnMove(
                        moveList, from, to, -1
                    );

                    // Double pawn push from rank 2.
                    if (rank == 1) {
                        Square doubleTo =
                            static_cast<Square>(from + 16);

                        if (!(pos.occupied & (1ULL << doubleTo))) {
                            moveList.push_back({
                                from, doubleTo, PAWN, -1
                            });
                        }
                    }
                }
            }

            // Normal captures, excluding the enemy king.
            Bitboard captures =
                whitePawnAttacks(1ULL << from) &
                enemyPieces & ~enemyKing;

            while (captures) {
                Square to =
                    static_cast<Square>(popLeastSignificantBit(captures));

                int captured =
                    getPieceAtSquare(pos, to, BLACK);

                addPawnMove(
                    moveList, from, to, captured
                );
            }

            // En passant
            if (pos.epSquare != SQ_NONE) {
                Square ep = pos.epSquare;

                int epIndex = static_cast<int>(ep);

                if ((whitePawnAttacks(1ULL << from) &
                     (1ULL << ep)) &&
                    epIndex >= 8 &&
                    (pos.blackPawns &
                     (1ULL << (epIndex - 8)))) {

                    moveList.push_back({
                        from, ep, PAWN, PAWN, EN_PASSANT
                    });
                }
            }
        }
        else {

            // Black moves towards decreasing square indices.
            if (rank > 0) {
                Square to =
                    static_cast<Square>(from - 8);

                if (!(pos.occupied & (1ULL << to))) {
                    addPawnMove(
                        moveList, from, to, -1
                    );

                    // Double pawn push from rank 7.
                    if (rank == 6) {
                        Square doubleTo =
                            static_cast<Square>(from - 16);

                        if (!(pos.occupied & (1ULL << doubleTo))) {
                            moveList.push_back({
                                from, doubleTo, PAWN, -1
                            });
                        }
                    }
                }
            }

            Bitboard captures =
                blackPawnAttacks(1ULL << from) &
                enemyPieces & ~enemyKing;

            while (captures) {
                Square to =
                    static_cast<Square>(popLeastSignificantBit(captures));

                int captured =
                    getPieceAtSquare(pos, to, WHITE);

                addPawnMove(
                    moveList, from, to, captured
                );
            }

            // En passant
            if (pos.epSquare != SQ_NONE) {
                Square ep = pos.epSquare;

                int epIndex = static_cast<int>(ep);

                if ((blackPawnAttacks(1ULL << from) &
                     (1ULL << ep)) &&
                    epIndex <= 55 &&
                    (pos.whitePawns &
                     (1ULL << (epIndex + 8)))) {

                    moveList.push_back({
                        from, ep, PAWN, PAWN, EN_PASSANT
                    });
                }
            }
        }
    }

    return moveList;
}

Bitboard& getPieceBitboard(
    Position& pos,
    Color side,
    int piece
) {
    if (side == WHITE) {
        switch (piece) {
            case PAWN:   return pos.whitePawns;
            case KNIGHT: return pos.whiteKnights;
            case BISHOP: return pos.whiteBishops;
            case ROOK:   return pos.whiteRooks;
            case QUEEN:  return pos.whiteQueens;
            case KING:   return pos.whiteKing;
        }
    }
    else {
        switch (piece) {
            case PAWN:   return pos.blackPawns;
            case KNIGHT: return pos.blackKnights;
            case BISHOP: return pos.blackBishops;
            case ROOK:   return pos.blackRooks;
            case QUEEN:  return pos.blackQueens;
            case KING:   return pos.blackKing;
        }
    }

    throw invalid_argument("Invalid piece type");
}



void makeMove(Position& pos, Move& move, Color side) {
    move.prevCastlingRights = pos.castlingRights;
    move.prevEpSquare = pos.epSquare;
    move.prevHalfmoveClock = pos.halfmoveClock;
    move.prevFullmoveNumber = pos.fullmoveNumber;

    move.prevZobristKey = pos.zobristKey;

    Bitboard fromBB = 1ULL << move.from;
    Bitboard toBB = 1ULL << move.to;

    Color enemy = (side == WHITE) ? BLACK : WHITE;

    int capturedSquare = static_cast<int>(move.to);

    int placedPiece =
        (move.promotionPiece != -1)
        ? move.promotionPiece
        : move.piece;


    // En-passant captures happen behind the destination square.
    if (move.type == EN_PASSANT) {
        capturedSquare += (side == WHITE) ? -8 : 8;
    }


// ============================================
// INCREMENTAL ZOBRIST HASH UPDATE
// ============================================

const auto& z = zobristKeys();

uint64_t hash = pos.zobristKey;

// Remove old castling and en passant state.
hash ^= z.castling[pos.castlingRights];

if (pos.epSquare != SQ_NONE) {
    hash ^= z.enPassant[
        static_cast<int>(pos.epSquare)
    ];
}

// Remove moving piece from its original square.
hash ^= z.piece[side][move.piece][move.from];

// Remove captured piece.
if (move.capturedPiece != -1) {

    hash ^= z.piece[enemy]
                 [move.capturedPiece]
                 [capturedSquare];
}

// Add moving piece at destination.
// For promotion, placedPiece is the promoted piece.
hash ^= z.piece[side][placedPiece][move.to];

// Hash rook movement during castling.
if (move.type == CASTLE_KING) {

    if (side == WHITE) {
        hash ^= z.piece[WHITE][ROOK][H1];
        hash ^= z.piece[WHITE][ROOK][F1];
    }
    else {
        hash ^= z.piece[BLACK][ROOK][H8];
        hash ^= z.piece[BLACK][ROOK][F8];
    }
}
else if (move.type == CASTLE_QUEEN) {

    if (side == WHITE) {
        hash ^= z.piece[WHITE][ROOK][A1];
        hash ^= z.piece[WHITE][ROOK][D1];
    }
    else {
        hash ^= z.piece[BLACK][ROOK][A8];
        hash ^= z.piece[BLACK][ROOK][D8];
    }
}
    // Remove captured piece.
    if (move.capturedPiece != -1) {
        Bitboard captureBB = 1ULL << capturedSquare;

        getPieceBitboard(
            pos, enemy, move.capturedPiece
        ) &= ~captureBB;
    }

    // Remove moving piece from its source square.
    getPieceBitboard(
        pos, side, move.piece
    ) &= ~fromBB;

    // Promotion replaces the pawn with the selected piece.

    getPieceBitboard(
        pos, side, placedPiece
    ) |= toBB;

    // Move the rook during castling.
    if (move.type == CASTLE_KING) {
        if (side == WHITE) {
            pos.whiteRooks &= ~(1ULL << H1);
            pos.whiteRooks |= (1ULL << F1);
        }
        else {
            pos.blackRooks &= ~(1ULL << H8);
            pos.blackRooks |= (1ULL << F8);
        }
    }
    else if (move.type == CASTLE_QUEEN) {
        if (side == WHITE) {
            pos.whiteRooks &= ~(1ULL << A1);
            pos.whiteRooks |= (1ULL << D1);
        }
        else {
            pos.blackRooks &= ~(1ULL << A8);
            pos.blackRooks |= (1ULL << D8);
        }
    }

    // Reset en-passant square unless a pawn double-pushes.
    pos.epSquare = SQ_NONE;

    if (move.piece == PAWN &&
        move.type == NORMAL &&
        abs(static_cast<int>(move.to) -
            static_cast<int>(move.from)) == 16) {

        pos.epSquare = static_cast<Square>(
            (static_cast<int>(move.from) +
             static_cast<int>(move.to)) / 2
        );
    }

    // Update castling rights after king movement.
    if (move.piece == KING) {
        if (side == WHITE)
            pos.castlingRights &= ~(WHITE_OO | WHITE_OOO);
        else
            pos.castlingRights &= ~(BLACK_OO | BLACK_OOO);
    }

    // Update castling rights after rook movement.
    if (move.piece == ROOK) {
        if (side == WHITE && move.from == A1)
            pos.castlingRights &= ~WHITE_OOO;

        if (side == WHITE && move.from == H1)
            pos.castlingRights &= ~WHITE_OO;

        if (side == BLACK && move.from == A8)
            pos.castlingRights &= ~BLACK_OOO;

        if (side == BLACK && move.from == H8)
            pos.castlingRights &= ~BLACK_OO;
    }

    // Update rights if a rook was captured on its home square.
    if (move.capturedPiece == ROOK) {
        if (enemy == WHITE && capturedSquare == A1)
            pos.castlingRights &= ~WHITE_OOO;

        if (enemy == WHITE && capturedSquare == H1)
            pos.castlingRights &= ~WHITE_OO;

        if (enemy == BLACK && capturedSquare == A8)
            pos.castlingRights &= ~BLACK_OOO;

        if (enemy == BLACK && capturedSquare == H8)
            pos.castlingRights &= ~BLACK_OO;
    }

    // Update move counters.
    if (move.piece == PAWN || move.capturedPiece != -1) {
        pos.halfmoveClock = 0;
    }
    else {
        pos.halfmoveClock++;
    }

    if (side == BLACK) {
        pos.fullmoveNumber++;
    }

    updateOccupancy(pos);

    // Add new castling and en passant state.
hash ^= z.castling[pos.castlingRights];

if (pos.epSquare != SQ_NONE) {
    hash ^= z.enPassant[
        static_cast<int>(pos.epSquare)
    ];
}

// Switch side to move.
hash ^= z.sideToMove;

// Save updated hash.
pos.zobristKey = hash;
}

void undoMove(Position& pos, const Move& move, Color side) {
    Bitboard fromBB = 1ULL << move.from;
    Bitboard toBB = 1ULL << move.to;

    Color enemy = (side == WHITE) ? BLACK : WHITE;

    int capturedSquare = static_cast<int>(move.to);

    if (move.type == EN_PASSANT) {
        capturedSquare += (side == WHITE) ? -8 : 8;
    }

    // Reverse rook movement during castling.
    if (move.type == CASTLE_KING) {
        if (side == WHITE) {
            pos.whiteRooks &= ~(1ULL << F1);
            pos.whiteRooks |= (1ULL << H1);
        }
        else {
            pos.blackRooks &= ~(1ULL << F8);
            pos.blackRooks |= (1ULL << H8);
        }
    }
    else if (move.type == CASTLE_QUEEN) {
        if (side == WHITE) {
            pos.whiteRooks &= ~(1ULL << D1);
            pos.whiteRooks |= (1ULL << A1);
        }
        else {
            pos.blackRooks &= ~(1ULL << D8);
            pos.blackRooks |= (1ULL << A8);
        }
    }

    // Remove the piece from the destination.
    int placedPiece =
        (move.promotionPiece != -1)
        ? move.promotionPiece
        : move.piece;

    getPieceBitboard(
        pos, side, placedPiece
    ) &= ~toBB;

    // Restore the original moving piece.
    getPieceBitboard(
        pos, side, move.piece
    ) |= fromBB;

    // Restore captured piece.
    if (move.capturedPiece != -1) {
        getPieceBitboard(
            pos, enemy, move.capturedPiece
        ) |= (1ULL << capturedSquare);
    }

    // Restore previous position state.
    pos.castlingRights = move.prevCastlingRights;
    pos.epSquare = move.prevEpSquare;

    pos.halfmoveClock = move.prevHalfmoveClock;
    pos.fullmoveNumber = move.prevFullmoveNumber;

    updateOccupancy(pos);
    pos.zobristKey = move.prevZobristKey;
}

vector<Move> getLegalMoves(Position& pos, Color side) {
    vector<Move> legalMoves;

    Color enemy =
        (side == WHITE) ? BLACK : WHITE;

    Bitboard kingBB =
        (side == WHITE) ? pos.whiteKing : pos.blackKing;

    // A valid position must have exactly one king.
    if (__builtin_popcountll(kingBB) != 1)
        return legalMoves;

    vector<Move> pseudoMoves =
        generateMoves(pos, side);

    for (Move& move : pseudoMoves) {
        makeMove(pos, move, side);

        Bitboard currentKing =
            (side == WHITE) ? pos.whiteKing : pos.blackKing;

        Square kingSquare =
            static_cast<Square>(
                __builtin_ctzll(currentKing)
            );

        bool inCheck =
            isSquareAttacked(pos, kingSquare, enemy);

        undoMove(pos, move, side);

        if (!inCheck) {
            legalMoves.push_back(move);
        }
    }

    return legalMoves;
}

bool isInCheck(const Position& pos, Color side) {
    Bitboard king =
        (side == WHITE) ? pos.whiteKing : pos.blackKing;

    if (__builtin_popcountll(king) != 1)
        return false;

    Square kingSquare =
        static_cast<Square>(
            __builtin_ctzll(king)
        );

    Color enemy =
        (side == WHITE) ? BLACK : WHITE;

    return isSquareAttacked(
        pos, kingSquare, enemy
    );
}

enum GameStatus {
    ONGOING,
    CHECKMATE,
    STALEMATE
};

GameStatus getGameStatus(
    Position& pos,
    Color side
) {
    vector<Move> moves =
        getLegalMoves(pos, side);

    if (!moves.empty())
        return ONGOING;

    if (isInCheck(pos, side))
        return CHECKMATE;

    return STALEMATE;
}

bool positionsEqual(
    const Position& a,
    const Position& b
) {
    return
        a.whitePawns == b.whitePawns &&
        a.whiteKnights == b.whiteKnights &&
        a.whiteBishops == b.whiteBishops &&
        a.whiteRooks == b.whiteRooks &&
        a.whiteQueens == b.whiteQueens &&
        a.whiteKing == b.whiteKing &&

        a.blackPawns == b.blackPawns &&
        a.blackKnights == b.blackKnights &&
        a.blackBishops == b.blackBishops &&
        a.blackRooks == b.blackRooks &&
        a.blackQueens == b.blackQueens &&
        a.blackKing == b.blackKing &&

        a.whitePieces == b.whitePieces &&
        a.blackPieces == b.blackPieces &&
        a.occupied == b.occupied &&

        a.castlingRights == b.castlingRights &&
        a.epSquare == b.epSquare &&

        a.halfmoveClock == b.halfmoveClock &&
        a.fullmoveNumber == b.fullmoveNumber;
}

void testMakeUndo(Position& pos, Color side) {
    Position original = pos;

    vector<Move> moves =
        getLegalMoves(pos, side);

    for (Move move : moves) {
        makeMove(pos, move, side);
        undoMove(pos, move, side);

        if (!positionsEqual(pos, original)) {
            cerr << "MAKE/UNDO FAILURE\n";
            cerr << "From: " << move.from
                 << " To: " << move.to << "\n";

            return;
        }
    }

    cout << "All make/undo tests passed.\n";
}

//draw by 50-move rule
bool isFiftyMoveDraw(const Position& pos) {
    return pos.halfmoveClock >= 100;
}

//draw by insufficient material
bool isInsufficientMaterial(const Position& pos) {
    if (pos.whitePawns || pos.blackPawns ||
        pos.whiteRooks || pos.blackRooks ||
        pos.whiteQueens || pos.blackQueens) {
        return false;
    }

    int whiteKnights =
        __builtin_popcountll(pos.whiteKnights);

    int blackKnights =
        __builtin_popcountll(pos.blackKnights);

    int whiteBishops =
        __builtin_popcountll(pos.whiteBishops);

    int blackBishops =
        __builtin_popcountll(pos.blackBishops);

    int totalMinor =
        whiteKnights + blackKnights +
        whiteBishops + blackBishops;

    if (totalMinor == 0)
        return true;

    if (totalMinor == 1)
        return true;

    if (whiteKnights == 0 &&
        blackKnights == 0) {

        Bitboard bishops =
            pos.whiteBishops | pos.blackBishops;

        bool allLight =
            (bishops & 0x55AA55AA55AA55AAULL) == bishops;

        bool allDark =
            (bishops & 0xAA55AA55AA55AA55ULL) == bishops;

        return allLight || allDark;
    }

    return false;
}


long long perft(int depth, Position& pos, Color side) {
    // Base case: if we hit the bottom of the tree, this position counts as 1 leaf node
    if (depth == 0) {
        return 1ULL;
    }

    long long nodes = 0;
    vector<Move> legalMoves = getLegalMoves(pos, side);
    Color nextSide = (side == WHITE) ? BLACK : WHITE;

    for (Move& m : legalMoves) {
        makeMove(pos, m, side);
        nodes += perft(depth - 1, pos, nextSide);
        undoMove(pos, m, side);
    }
    return nodes;
}


//perft regression test
void dividePerft(
    Position& pos,
    Color side,
    int depth
) {
    vector<Move> moves =
        getLegalMoves(pos, side);

    Color nextSide =
        (side == WHITE) ? BLACK : WHITE;

    long long total = 0;

    for (Move move : moves) {
        makeMove(pos, move, side);

        long long nodes =
            perft(depth - 1, pos, nextSide);

        undoMove(pos, move, side);

        cout << move.from << " -> "
             << move.to << ": "
             << nodes << "\n";

        total += nodes;
    }

    cout << "Total nodes: " << total << "\n";
}


// ============================================
// ZOBRIST HASH REGRESSION TEST
// ============================================

void testZobrist(Position& pos, Color side) {

    cout << "\n=== ZOBRIST HASH TEST ===\n";

    uint64_t originalHash = pos.zobristKey;

    // Verify initial hash.
    uint64_t calculatedHash =
        computeZobristHash(pos, side);

    if (originalHash != calculatedHash) {
        cout << "FAIL: Initial hash mismatch\n";
        return;
    }

    vector<Move> moves = getLegalMoves(pos, side);

    Color nextSide =
        (side == WHITE) ? BLACK : WHITE;

    int passed = 0;
    int failed = 0;

    for (Move move : moves) {

        // Make move.
        makeMove(pos, move, side);

        // Independently recalculate the hash.
        uint64_t expectedHash =
            computeZobristHash(pos, nextSide);

        if (pos.zobristKey != expectedHash) {

            cout << "FAIL: Hash mismatch after move "
                 << move.from << " -> " << move.to << "\n";

            failed++;
        }
        else {
            passed++;
        }

        // Undo move.
        undoMove(pos, move, side);

        // Verify restoration.
        if (pos.zobristKey != originalHash) {

            cout << "FAIL: Hash restoration failed\n";

            failed++;
        }
    }

    cout << "Moves tested: " << moves.size() << '\n';
    cout << "Checks passed: " << passed << '\n';
    cout << "Checks failed: " << failed << '\n';

    if (failed == 0) {
        cout << "ALL ZOBRIST TESTS PASSED!\n";
    }
    else {
        cout << "ZOBRIST TEST FAILED!\n";
    }
}



// Moves + attacks
void moveWhitePawn(Position& pos, Square from, Square to){
    pos.whitePawns &= ~(1ULL << from); // remove it from the previous position
    pos.whitePawns |= (1ULL << to); 
    updateOccupancy(pos);
}

Bitboard knightAttacks(Bitboard knights){
    Bitboard moves = 0;

    Bitboard noA  = knights & ~FILE_A;
    Bitboard noAB = knights & ~(FILE_A | FILE_B);
    Bitboard noH  = knights & ~FILE_H;
    Bitboard noGH = knights & ~(FILE_G | FILE_H);


    // Move upwards
    moves |= noH  << 17;   // +2 rank +1 file
    moves |= noA  << 15;   // +2 rank -1 file
    moves |= noGH << 10;   // +1 rank +2 file
    moves |= noAB << 6;    // +1 rank -2 file


    // Move downwards
    moves |= noH  >> 15;   // -2 rank +1 file
    moves |= noA  >> 17;   // -2 rank -1 file
    moves |= noGH >> 6;    // -1 rank +2 file
    moves |= noAB >> 10;   // -1 rank -2 file


    return moves;
}

Bitboard kingAttacks(Bitboard king) {
    Bitboard moves = 0;
     
    Bitboard noA = king & ~FILE_A;
    Bitboard noH = king & ~FILE_H;

    // Straight Up and Down
    moves |= king << 8;
    moves |= king >> 8;

    // Lateral Moves (Left / Right)
    moves |= noH << 1; // Right
    moves |= noA >> 1; // Left

    moves |= noH << 9; // Up-Right
    moves |= noA << 7; // Up-Left

    moves |= noA >> 9; // Down-Left
    moves |= noH >> 7; // Down-Right

    return moves;
}

Bitboard whitePawnAttacks(Bitboard pawns) {
    Bitboard noA = pawns & ~FILE_A;
    Bitboard noH = pawns & ~FILE_H;

    Bitboard attacks = 0;
    attacks |= noA << 7; // Diagonal Up-Left
    attacks |= noH << 9; // Diagonal Up-Right
    return attacks;
}

Bitboard blackPawnAttacks(Bitboard pawns) {
    Bitboard noA = pawns & ~FILE_A;
    Bitboard noH = pawns & ~FILE_H;

    Bitboard attacks = 0;
    attacks |= noA >> 9; // Diagonal Down-Left
    attacks |= noH >> 7; // Diagonal Down-Right
    return attacks;
}

// Sliding pieces
Bitboard bishopAttacks(Square sq, Bitboard occupied) {
    Bitboard attacks = 0;
    
    int dr[4] = { 1, 1, -1, -1 };
    int df[4] = { 1, -1, 1, -1 };
    
    int startRank = sq / 8;
    int startFile = sq % 8;

    for (int i = 0; i < 4; i++) {
        int r = startRank + dr[i];
        int f = startFile + df[i];

        // keep sliding in this direction until hit the edge of the board
        while (r >= 0 && r < 8 && f >= 0 && f < 8) {
            int targetSq = r * 8 + f;
            attacks |= (1ULL << targetSq);

            // stop on blocked
            if (occupied & (1ULL << targetSq)) {
                break;
            }
            r += dr[i];
            f += df[i];
        }
    }
    return attacks;
}

Bitboard rookAttacks(Square sq, Bitboard occupied) {
    Bitboard attacks = 0;
    
    // Up, Down, Right, Left
    int dr[4] = { 1, -1, 0, 0 };
    int df[4] = { 0, 0, 1, -1 };
    
    int startRank = sq / 8;
    int startFile = sq % 8;

    for (int i = 0; i < 4; i++) {
        int r = startRank + dr[i];
        int f = startFile + df[i];

        // slide until hit the board edge
        while (r >= 0 && r < 8 && f >= 0 && f < 8) {
            int targetSq = r * 8 + f;
            attacks |= (1ULL << targetSq);

            // stop sliding if blocked.
            if (occupied & (1ULL << targetSq)) {
                break;
            }
            r += dr[i];
            f += df[i];
        }
    }
    return attacks;
}

Bitboard queenAttacks(Square sq, Bitboard occupied) {
    return rookAttacks(sq, occupied) | bishopAttacks(sq, occupied);
}

// // Maps structural piece placement to its Opening Name and Recommended Move
// const unordered_map<string, pair<string, string>> OPENING_BOOK = {
//     {"rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR", {"Starting Position", "e2e4"}},
//     {"rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR", {"King's Pawn Game (1.e4)", "e7e5"}},
//     {"rnbqkbnr/pppp1ppp/8/4p3/4P3/8/PPPP1PPP/RNBQKBNR", {"Open Game (1.e4 e5)", "g1f3"}},
//     {"rnbqkbnr/pppppppp/8/8/3P4/8/PPP1PPPP/RNBQKBNR", {"Queen's Pawn Game (1.d4)", "d7d5"}}
// };

// Extracts just the board array portion from any incoming FEN string
string getPiecePlacementKey(const string& fen) {
    stringstream ss(fen);
    string piecePlacement;
    ss >> piecePlacement;
    return piecePlacement;
}


//useless stuff here btw
// Checks if the current board arrangement is an established opening
// void checkStandardOpening(const string& currentFen) {
//     string key = getPiecePlacementKey(currentFen);
//     auto it = OPENING_BOOK.find(key);
    
//     cout << "\n=================================\n";
//     cout << "       OPENING BOOK DETECTOR       \n";
//     cout << "=================================\n";
//     if (it != OPENING_BOOK.end()) {
//         cout << "Detected Setup : " << it->second.first << "\n";
//         cout << "Book Move Choice: " << it->second.second << "\n";
//     } else {
//         cout << "Result: Position out of book. Engine calculation required.\n";
//     }
//     cout << "=================================\n\n";
// }

// eval

// --- EVALUATION PARAMETERS ---
const int PIECE_VALUES[] = { 100, 320, 330, 500, 900, 20000 }; // PAWN, KNIGHT, BISHOP, ROOK, QUEEN, KING

// Piece-Square Tables (Higher values mean better positional placement)
const int PAWN_PST[64] = {
      0,  0,  0,  0,  0,  0,  0,  0,
     50, 50, 50, 50, 50, 50, 50, 50,
     10, 10, 20, 30, 30, 20, 10, 10,
      5,  5, 10, 25, 25, 10,  5,  5,
      0,  0,  0, 20, 20,  0,  0,  0,
      5, -5,-10,  0,  0,-10, -5,  5,
      5, 10, 10,-20,-20, 10, 10,  5,
      0,  0,  0,  0,  0,  0,  0,  0
};

const int KNIGHT_PST[64] = {
    -50,-40,-30,-30,-30,-30,-40,-50,
    -40,-20,  0,  0,  0,  0,-20,-40,
    -30,  0, 10, 15, 15, 10,  0,-30,
    -30,  5, 15, 20, 20, 15,  5,-30,
    -30,  0, 15, 20, 20, 15,  0,-30,
    -30,  5, 10, 15, 15, 10,  5,-30,
    -40,-20,  0,  5,  5,  0,-20,-40,
    -50,-40,-30,-30,-30,-30,-40,-50
};

const int BISHOP_PST[64] = {
    -20,-10,-10,-10,-10,-10,-10,-20,
    -10,  0,  0,  0,  0,  0,  0,-10,
    -10,  0,  5, 10, 10,  5,  0,-10,
    -10,  5,  5, 10, 10,  5,  5,-10,
    -10,  0, 10, 10, 10, 10,  0,-10,
    -10, 10, 10, 10, 10, 10, 10,-10,
    -10,  5,  0,  0,  0,  0,  5,-10,
    -20,-10,-10,-10,-10,-10,-10,-20
};

const int ROOK_PST[64] = {
      0,  0,  0,  0,  0,  0,  0,  0,
      5, 10, 10, 10, 10, 10, 10,  5,
     -5,  0,  0,  0,  0,  0,  0, -5,
     -5,  0,  0,  0,  0,  0,  0, -5,
     -5,  0,  0,  0,  0,  0,  0, -5,
     -5,  0,  0,  0,  0,  0,  0, -5,
     -5,  0,  0,  0,  0,  0,  0, -5,
      0,  0,  0,  5,  5,  0,  0,  0
};

const int QUEEN_PST[64] = {
    -20,-10,-10, -5, -5,-10,-10,-20,
    -10,  0,  0,  0,  0,  0,  0,-10,
    -10,  0,  5,  5,  5,  5,  0,-10,
     -5,  0,  5,  5,  5,  5,  0, -5,
      0,  0,  5,  5,  5,  5,  0, -5,
    -10,  5,  5,  5,  5,  5,  0,-10,
    -10,  0,  5,  0,  0,  0,  0,-10,
    -20,-10,-10, -5, -5,-10,-10,-20
};

const int KING_MIDDLE_PST[64] = {
    -30,-40,-40,-50,-50,-40,-40,-30,
    -30,-40,-40,-50,-50,-40,-40,-30,
    -30,-40,-40,-50,-50,-40,-40,-30,
    -30,-40,-40,-50,-50,-40,-40,-30,
    -20,-30,-30,-40,-40,-30,-30,-20,
    -10,-20,-20,-20,-20,-20,-20,-10,
     20, 20,  0,  0,  0,  0, 20, 20,
     20, 30, 10,  0,  0, 10, 30, 20
};

// Main Static Evaluation Function
int evaluate(const Position& pos) {
    int score = 0;
    Bitboard wp = pos.whitePawns, wn = pos.whiteKnights;
    Bitboard wb = pos.whiteBishops, wr = pos.whiteRooks;
    Bitboard wq = pos.whiteQueens, wk = pos.whiteKing;
    Bitboard bp = pos.blackPawns, bn = pos.blackKnights;
    Bitboard bb = pos.blackBishops, br = pos.blackRooks;
    Bitboard bq = pos.blackQueens, bk = pos.blackKing;

    while (wp) { int sq=popLeastSignificantBit(wp); score += PIECE_VALUES[PAWN]+PAWN_PST[sq]; }
    while (wn) { int sq=popLeastSignificantBit(wn); score += PIECE_VALUES[KNIGHT]+KNIGHT_PST[sq]; }
    while (wb) { int sq=popLeastSignificantBit(wb); score += PIECE_VALUES[BISHOP]+BISHOP_PST[sq]; }
    while (wr) { int sq=popLeastSignificantBit(wr); score += PIECE_VALUES[ROOK]+ROOK_PST[sq]; }
    while (wq) { int sq=popLeastSignificantBit(wq); score += PIECE_VALUES[QUEEN]+QUEEN_PST[sq]; }
    while (wk) { int sq=popLeastSignificantBit(wk); score += PIECE_VALUES[KING]+KING_MIDDLE_PST[sq]; }
    while (bp) { int sq=popLeastSignificantBit(bp); score -= PIECE_VALUES[PAWN]+PAWN_PST[sq^56]; }
    while (bn) { int sq=popLeastSignificantBit(bn); score -= PIECE_VALUES[KNIGHT]+KNIGHT_PST[sq^56]; }
    while (bb) { int sq=popLeastSignificantBit(bb); score -= PIECE_VALUES[BISHOP]+BISHOP_PST[sq^56]; }
    while (br) { int sq=popLeastSignificantBit(br); score -= PIECE_VALUES[ROOK]+ROOK_PST[sq^56]; }
    while (bq) { int sq=popLeastSignificantBit(bq); score -= PIECE_VALUES[QUEEN]+QUEEN_PST[sq^56]; }
    while (bk) { int sq=popLeastSignificantBit(bk); score -= PIECE_VALUES[KING]+KING_MIDDLE_PST[sq^56]; }

    // Pawn structure: doubled and isolated pawns are liabilities;
    // passed pawns receive a rank-scaled bonus.
    auto pawnStructure = [](Bitboard own, Bitboard enemy, bool white) {
        int value = 0;
        int fileCount[8] = {};
        Bitboard scan = own;
        while (scan) { int sq=popLeastSignificantBit(scan); ++fileCount[sq%8]; }
        for (int f=0; f<8; ++f) {
            if (fileCount[f] > 1) value -= 14 * (fileCount[f]-1);
            if (fileCount[f] && (f==0 || fileCount[f-1]==0) && (f==7 || fileCount[f+1]==0))
                value -= 12 * fileCount[f];
        }
        scan = own;
        while (scan) {
            int sq=popLeastSignificantBit(scan), file=sq%8, rank=sq/8;
            bool passed=true;
            for (int ef=max(0,file-1); ef<=min(7,file+1); ++ef) {
                Bitboard fileMask=0x0101010101010101ULL << ef;
                Bitboard enemyOnFile=enemy & fileMask;
                while (enemyOnFile) {
                    int esq=popLeastSignificantBit(enemyOnFile);
                    int erank=esq/8;
                    if (white ? erank>rank : erank<rank) passed=false;
                }
            }
            if (passed) value += (white ? rank : 7-rank) * 9;
        }
        return value;
    };
    score += pawnStructure(pos.whitePawns, pos.blackPawns, true);
    score -= pawnStructure(pos.blackPawns, pos.whitePawns, false);

    // King safety: reward pawn cover and penalise enemy attacks in the king zone.
    auto kingSafety = [&](Color side) {
        Bitboard king = side==WHITE ? pos.whiteKing : pos.blackKing;
        if (!king) return 0;
        int ks=__builtin_ctzll(king), file=ks%8, rank=ks/8;
        Color enemy=side==WHITE ? BLACK : WHITE;
        Bitboard ownPawns=side==WHITE ? pos.whitePawns : pos.blackPawns;
        Bitboard zone=kingAttacks(king) | king;
        int safety=0, cover=0, attacks=0;
        for (int df=-1; df<=1; ++df) {
            int f=file+df;
            if (f<0 || f>7) continue;
            int r=rank+(side==WHITE ? 1 : -1);
            if (r>=0 && r<8 && (ownPawns & (1ULL<<(r*8+f)))) ++cover;
        }
        safety += cover*12;
        Bitboard z=zone;
        while(z) {
            int sq=popLeastSignificantBit(z);
            if(isSquareAttacked(pos, static_cast<Square>(sq), enemy)) ++attacks;
        }
        safety -= attacks*10;
        // Penalise open files adjacent to the king and enemy heavy-piece pressure.
        Bitboard enemyRooks = enemy==WHITE ? pos.whiteRooks : pos.blackRooks;
        Bitboard enemyQueens = enemy==WHITE ? pos.whiteQueens : pos.blackQueens;
        Bitboard enemyBishops = enemy==WHITE ? pos.whiteBishops : pos.blackBishops;
        Bitboard enemyKnights = enemy==WHITE ? pos.whiteKnights : pos.blackKnights;
        for (int df=-1; df<=1; ++df) {
            int f=file+df; if (f<0 || f>7) continue;
            Bitboard fm=0x0101010101010101ULL << f;
            bool ownPawn=(ownPawns & fm)!=0;
            Bitboard enemyPawns=enemy==WHITE ? pos.whitePawns : pos.blackPawns;
            bool enemyPawn=(enemyPawns & fm)!=0;
            if (!ownPawn) safety -= enemyPawn ? 7 : 15;
            if ((enemyRooks | enemyQueens) & fm) safety -= 9;
        }
        int enemyHeavy=__builtin_popcountll(enemyQueens)*2 + __builtin_popcountll(enemyRooks);
        int nearby=__builtin_popcountll((enemyKnights | enemyBishops) & (zone | kingAttacks(zone)));
        safety -= min(30, enemyHeavy * nearby * 3);
        if ((side==WHITE && rank<=1) || (side==BLACK && rank>=6)) safety += 12;
        return safety;
    };
    score += kingSafety(WHITE);
    score -= kingSafety(BLACK);

    // Development, center control and rook-file activity. These terms are
    // deliberately modest so they guide opening play without overriding tactics.
    auto positionalExtras = [&](Color side) {
        Bitboard ownPawns = side==WHITE ? pos.whitePawns : pos.blackPawns;
        Bitboard enemyPawns = side==WHITE ? pos.blackPawns : pos.whitePawns;
        Bitboard knights = side==WHITE ? pos.whiteKnights : pos.blackKnights;
        Bitboard bishops = side==WHITE ? pos.whiteBishops : pos.blackBishops;
        Bitboard rooks = side==WHITE ? pos.whiteRooks : pos.blackRooks;
        Bitboard queens = side==WHITE ? pos.whiteQueens : pos.blackQueens;
        int value = 0;

        // Bishop pair and minor-piece development in the opening.
        if (__builtin_popcountll(bishops) >= 2) value += 28;
        int phasePieces = __builtin_popcountll(pos.whiteQueens | pos.blackQueens) * 4
                        + __builtin_popcountll(pos.whiteRooks | pos.blackRooks) * 2
                        + __builtin_popcountll(pos.whiteBishops | pos.blackBishops)
                        + __builtin_popcountll(pos.whiteKnights | pos.blackKnights);
        if (phasePieces >= 10) {
            Bitboard homeKnights = side==WHITE
                ? ((1ULL<<B1) | (1ULL<<G1)) : ((1ULL<<B8) | (1ULL<<G8));
            Bitboard homeBishops = side==WHITE
                ? ((1ULL<<C1) | (1ULL<<F1)) : ((1ULL<<C8) | (1ULL<<F8));
            value -= 10 * __builtin_popcountll(knights & homeKnights);
            value -= 8 * __builtin_popcountll(bishops & homeBishops);
            if (queens) {
                int qsq = __builtin_ctzll(queens);
                int homeRank = side==WHITE ? 0 : 7;
                if (qsq/8 != homeRank) value -= 8;
            }
        }

        // Central pawn presence and attacks on the four central squares.
        const Bitboard center = (1ULL<<D4) | (1ULL<<E4) | (1ULL<<D5) | (1ULL<<E5);
        value += 8 * __builtin_popcountll(ownPawns & center);
        Bitboard minorAttacks = 0;
        Bitboard nscan = knights;
        while (nscan) minorAttacks |= knightAttacks(1ULL << popLeastSignificantBit(nscan));
        Bitboard bscan = bishops;
        while (bscan) minorAttacks |= bishopAttacks(static_cast<Square>(popLeastSignificantBit(bscan)), pos.occupied);
        value += 2 * __builtin_popcountll(minorAttacks & center);

        // Rooks on open and semi-open files.
        Bitboard rscan = rooks;
        while (rscan) {
            int sq = popLeastSignificantBit(rscan), file = sq % 8;
            Bitboard fileMask = 0x0101010101010101ULL << file;
            if (!(ownPawns & fileMask)) value += (enemyPawns & fileMask) ? 10 : 18;
        }
        return value;
    };
    score += positionalExtras(WHITE);
    score -= positionalExtras(BLACK);
    return score;
}


// ============================================
// NEGAMAX + ALPHA-BETA PRUNING
// ============================================

const int SEARCH_INFINITY = 32000;
const int MATE_SCORE = 30000;

struct SearchStats {
    uint64_t nodes = 0;
    uint64_t ttHits = 0;
    uint64_t ttProbes = 0;
    uint64_t ttCutoffs = 0;
    bool aborted = false;
    vector<uint64_t> repetitionPath;
    uint64_t repetitionDraws = 0;
    uint64_t nullMoveCutoffs = 0;
    uint64_t seePruned = 0;
};

struct SearchResult {
    Move bestMove{};
    bool hasBestMove = false;
    bool completed = true;
    int score = 0;
    uint64_t nodes = 0;
    uint64_t ttHits = 0;
    uint64_t ttProbes = 0;
    uint64_t ttCutoffs = 0;
    uint64_t nullMoveCutoffs = 0;
    double elapsedMs = 0.0;
    double nodesPerSecond = 0.0;
    double timePerNodeUs = 0.0;
    double ttHitRate = 0.0;
    double effectiveBranchingFactor = 0.0;
};

// ============================================
// TRANSPOSITION TABLE
// ============================================

enum TTFlag {
    TT_EXACT,
    TT_LOWERBOUND,
    TT_UPPERBOUND
};

struct TTEntry {
    uint64_t key = 0;
    int depth = -1;
    int score = 0;
    int halfmoveClock = 0;

    TTFlag flag = TT_EXACT;

    Move bestMove{};
    bool hasBestMove = false;
};

const size_t TT_SIZE = 1ULL << 18;

// Static table: allocated once and reused.
vector<TTEntry>& transpositionTable() {
    static vector<TTEntry> table(TT_SIZE);
    return table;
}

void clearTranspositionTable() {
    fill(
        transpositionTable().begin(),
        transpositionTable().end(),
        TTEntry{}
    );
}

// Convert mate scores before storing them.
// This makes mate distance independent of the current search ply.
int scoreToTT(int score, int ply) {
    if (score > MATE_SCORE - 1000)
        return score + ply;

    if (score < -MATE_SCORE + 1000)
        return score - ply;

    return score;
}

// Reverse the conversion when retrieving a score.
int scoreFromTT(int score, int ply) {
    if (score > MATE_SCORE - 1000)
        return score - ply;

    if (score < -MATE_SCORE + 1000)
        return score + ply;

    return score;
}


// Returns the score from the perspective of the side to move.
int evaluateForSide(const Position& pos, Color side) {
    int score = evaluate(pos);

    return (side == WHITE) ? score : -score;
}

// ============================================
// MOVE ORDERING
// ============================================

bool isSearchRepetition(const SearchStats& stats, uint64_t key) {
    int occurrences = 0;
    for (uint64_t prior : stats.repetitionPath) {
        if (prior == key && ++occurrences >= 3) return true;
    }
    return false;
}


// Assign a priority score to each move.
// Higher scores are searched first.

const int MAX_SEARCH_PLY = 128;
Move killerMoves[MAX_SEARCH_PLY][2];
bool killerValid[MAX_SEARCH_PLY][2] = {};
int historyScores[2][64][64] = {};

void clearMoveHeuristics() {
    for (int p=0; p<MAX_SEARCH_PLY; ++p)
        for (int k=0; k<2; ++k) killerValid[p][k]=false;
    for (auto& side : historyScores)
        for (auto& from : side)
            fill(begin(from), end(from), 0);
}

bool isQuietMove(const Move& m) {
    return m.capturedPiece == -1 && m.type != EN_PASSANT && m.promotionPiece == -1;
}

// Static Exchange Evaluation. It follows the legal least-valuable-attacker
// sequence on one target square. A copied Position keeps this side-effect free.
int pieceValueSafe(int piece) {
    return (piece >= PAWN && piece <= KING) ? PIECE_VALUES[piece] : 0;
}

int seeContinuation(Position& pos, Color side, Square target, int depth) {
    if (depth >= 16) return 0;
    vector<Move> legal = getLegalMoves(pos, side);
    Move* least = nullptr;
    int leastValue = 100000;
    for (Move& m : legal) {
        if (m.to != target || (m.capturedPiece == -1 && m.type != EN_PASSANT)) continue;
        int v = pieceValueSafe(m.piece);
        if (v < leastValue) { leastValue = v; least = &m; }
    }
    if (!least) return 0;
    Move capture = *least;
    int captured = pieceValueSafe(capture.capturedPiece);
    int promotionGain = capture.promotionPiece == -1 ? 0 :
        pieceValueSafe(capture.promotionPiece) - PIECE_VALUES[PAWN];
    makeMove(pos, capture, side);
    int reply = seeContinuation(pos, side == WHITE ? BLACK : WHITE, target, depth + 1);
    undoMove(pos, capture, side);
    return max(0, captured + promotionGain - reply);
}

int staticExchangeEvaluation(const Position& pos, const Move& move, Color side) {
    if (move.capturedPiece == -1 && move.type != EN_PASSANT && move.promotionPiece == -1) return 0;
    Position copy = pos;
    Move first = move;
    int immediate = pieceValueSafe(move.capturedPiece);
    if (move.type == EN_PASSANT) immediate = PIECE_VALUES[PAWN];
    if (move.promotionPiece != -1) immediate += pieceValueSafe(move.promotionPiece) - PIECE_VALUES[PAWN];
    makeMove(copy, first, side);
    int reply = seeContinuation(copy, side == WHITE ? BLACK : WHITE, move.to, 0);
    return immediate - reply;
}

int scoreMove(const Move& move) {

    int score = 0;

    bool isCapture = (move.capturedPiece != -1);
    bool isPromotion = (move.promotionPiece != -1);

    // 1. Capture promotions
    if (isCapture && isPromotion) {

        score = 300000
              + PIECE_VALUES[move.capturedPiece] * 10
              - PIECE_VALUES[move.piece]
              + PIECE_VALUES[move.promotionPiece];
    }

    // 2. Quiet promotions
    else if (isPromotion) {

        score = 200000
              + PIECE_VALUES[move.promotionPiece];
    }

    // 3. Normal captures: MVV-LVA
    else if (isCapture) {

        score = 100000
              + PIECE_VALUES[move.capturedPiece] * 10
              - PIECE_VALUES[move.piece];
    }

    return score;
}


bool sameMove(const Move& a, const Move& b) {
    return a.from == b.from &&
           a.to == b.to &&
           a.promotionPiece == b.promotionPiece &&
           a.type == b.type;
}


// Sort moves from highest priority to lowest priority.
thread_local const Position* orderingPosition = nullptr;

void orderMoves(vector<Move>& moves,
                const Move* preferredMove = nullptr,
                const SearchStats* stats = nullptr,
                int ply = 0,
                Color side = WHITE) {
    (void)stats;
    // Compute expensive SEE scores once per move, not inside the sort comparator.
    vector<pair<Move, int>> scored;
    scored.reserve(moves.size());
    for (const Move& m : moves) {
        int value = 0;
        if (preferredMove && sameMove(m, *preferredMove)) {
            value = 100000000;
        } else if (m.capturedPiece != -1 || m.type == EN_PASSANT) {
            int see = orderingPosition
                ? staticExchangeEvaluation(*orderingPosition, m, side) : 0;
            value = (see >= 0 ? 120000 : 30000) + see * 8 + scoreMove(m) / 100;
        } else {
            value = scoreMove(m);
            if (ply < MAX_SEARCH_PLY) {
                if (killerValid[ply][0] && sameMove(m, killerMoves[ply][0])) value += 90000;
                else if (killerValid[ply][1] && sameMove(m, killerMoves[ply][1])) value += 80000;
            }
            value += historyScores[side][m.from][m.to];
        }
        scored.emplace_back(m, value);
    }
    stable_sort(scored.begin(), scored.end(),
        [](const auto& a, const auto& b) { return a.second > b.second; });
    for (size_t i = 0; i < moves.size(); ++i) moves[i] = scored[i].first;
}


const int MAX_QUIESCENCE_PLY = 16;
const int HARD_QUIESCENCE_PLY = 32;

int quiescence(Position& pos,
               Color side,
               int alpha,
               int beta,
               int ply,
               SearchStats& stats,
               int qply = 0) {

    if (searchShouldStop()) {
        stats.aborted = true;
        return 0;
    }

    stats.nodes++;
    if (isSearchRepetition(stats, pos.zobristKey)) { ++stats.repetitionDraws; return 0; }

    bool inCheck = isInCheck(pos, side);

    // Generate legal moves to detect checkmate and stalemate.
    vector<Move> moves = getLegalMoves(pos, side);

    if (moves.empty()) {
        if (inCheck) {
            return -MATE_SCORE + ply;
        }
        return 0;
    }

    if (isFiftyMoveDraw(pos) || isInsufficientMaterial(pos)) {
        return 0;
    }

    // Normal qsearch cap applies outside check. At the hard cap, never
    // stand-pat in check: examine each legal evasion once, then evaluate.
    if (qply >= MAX_QUIESCENCE_PLY && !inCheck)
        return evaluateForSide(pos, side);
    if (qply >= HARD_QUIESCENCE_PLY) {
        if (!inCheck) return evaluateForSide(pos, side);
        int best = -SEARCH_INFINITY;
        Color enemy = side==WHITE ? BLACK : WHITE;
        for (Move& evasion : moves) {
            makeMove(pos, evasion, side);
            int score = -evaluateForSide(pos, enemy);
            undoMove(pos, evasion, side);
            best = max(best, score);
        }
        return best;
    }
    int bestScore = -SEARCH_INFINITY;

    // Stand-pat evaluation is allowed only when not in check.
    if (!inCheck) {

        int standPat = evaluateForSide(pos, side);

        if (standPat >= beta) {
            return standPat;
        }

        if (standPat > alpha) {
            alpha = standPat;
        }

        bestScore = standPat;
    }

    vector<Move> tacticalMoves;

    if (inCheck) {

        // When in check, search every legal evasion.
        tacticalMoves = moves;

    } else {

        // Otherwise, search captures and promotions only.
        for (const Move& move : moves) {

            bool isCapture = move.capturedPiece != -1 ||
                             move.type == EN_PASSANT;

            bool isPromotion = move.promotionPiece != -1;

            if (isCapture || isPromotion) {
                tacticalMoves.push_back(move);
            }
        }
    }

    // Reuse your existing MVV-LVA and promotion ordering.
    orderingPosition = &pos;
    orderMoves(tacticalMoves, nullptr, &stats, ply, side);

    Color nextSide = (side == WHITE) ? BLACK : WHITE;

    for (Move& move : tacticalMoves) {

        makeMove(pos, move, side);
        stats.repetitionPath.push_back(pos.zobristKey);

        int score = -quiescence(
            pos,
            nextSide,
            -beta,
            -alpha,
            ply + 1,
            stats,
            qply + 1
        );

        stats.repetitionPath.pop_back();
        undoMove(pos, move, side);

        if (stats.aborted) {
            return 0;
        }

        if (score > bestScore) {
            bestScore = score;
        }

        if (score > alpha) {
            alpha = score;
        }

        // Beta cutoff.
        if (alpha >= beta) {
            break;
        }
    }

    return bestScore;
}

// Recursive Negamax search with Alpha-Beta pruning.

int negamax(Position& pos,
            Color side,
            int depth,
            int alpha,
            int beta,
            int ply,
            SearchStats& stats,
            bool allowNullMove = true,
            int checkExtensionsLeft = 2) {

    if (searchShouldStop()) {
        stats.aborted = true;
        return 0;
    }

    // Bound the main search even through long checking sequences. Check
    // extensions are useful, but must never allow unbounded recursion.
    if (ply >= MAX_SEARCH_PLY - 2) {
        return quiescence(pos, side, alpha, beta, ply, stats);
    }

    // Quiescence handles depth-zero nodes.
    if (depth <= 0) {
        return quiescence(
            pos, side, alpha, beta, ply, stats
        );
    }

    stats.nodes++;
    if (isSearchRepetition(stats, pos.zobristKey)) { ++stats.repetitionDraws; return 0; }

    const int alphaOriginal = alpha;
    const int betaOriginal = beta;

    // ========================================
    // 1. PROBE TRANSPOSITION TABLE
    // ========================================

    uint64_t key = pos.zobristKey;

    size_t ttIndex = key % TT_SIZE;
        TTEntry& entry = transpositionTable()[ttIndex];

    Move ttMove{};
    bool hasTTMove = false;

    ++stats.ttProbes;
    if (entry.depth >= 0 && entry.key == key) {

        stats.ttHits++;

        // The move is useful for ordering even if
        // the cached score cannot safely be reused.
        if (entry.hasBestMove) {
            ttMove = entry.bestMove;
            hasTTMove = true;
        }

        // Halfmove clock must match because the
        // fifty-move rule affects the search score.
        bool pathHasCycle = false;
        for (size_t i = 0; i < stats.repetitionPath.size() && !pathHasCycle; ++i) {
            for (size_t j = i + 1; j < stats.repetitionPath.size(); ++j) {
                if (stats.repetitionPath[i] == stats.repetitionPath[j]) {
                    pathHasCycle = true;
                    break;
                }
            }
        }
        if (!pathHasCycle && entry.halfmoveClock == pos.halfmoveClock &&
            entry.depth >= depth) {

            int ttScore = scoreFromTT(
                entry.score, ply
            );

            if (entry.flag == TT_EXACT) {
                stats.ttCutoffs++;
                return ttScore;
            }

            if (entry.flag == TT_LOWERBOUND &&
                ttScore >= beta) {
                stats.ttCutoffs++;
                return ttScore;
            }

            if (entry.flag == TT_UPPERBOUND &&
                ttScore <= alpha) {
                stats.ttCutoffs++;
                return ttScore;
            }
        }
    }

    // Null-move pruning: only in non-check positions with sufficient material.
    // Disable near the horizon and in pawn-only/minor-only endings to reduce zugzwang risk.
    if (allowNullMove && depth >= 3 && ply > 0 &&
        !isInCheck(pos, side) && beta < MATE_SCORE - 1000 &&
        beta > -MATE_SCORE + 1000) {
        Bitboard ownNonPawns = side == WHITE
            ? (pos.whiteKnights | pos.whiteBishops | pos.whiteRooks | pos.whiteQueens)
            : (pos.blackKnights | pos.blackBishops | pos.blackRooks | pos.blackQueens);
        Bitboard ownMajors = side == WHITE ? (pos.whiteRooks | pos.whiteQueens)
                                           : (pos.blackRooks | pos.blackQueens);
        // Conservative zugzwang guard: require a rook or queen. Minor-piece

        if (ownNonPawns && ownMajors) {
            Position nullPos = pos;
            nullPos.epSquare = SQ_NONE;
            ++nullPos.halfmoveClock;
            if (side == BLACK) ++nullPos.fullmoveNumber;
            nullPos.zobristKey = computeZobristHash(nullPos, side == WHITE ? BLACK : WHITE);
            const int reduction = 2 + depth / 6;
            int nullScore = -negamax(nullPos, side == WHITE ? BLACK : WHITE,
                                     depth - 1 - reduction, -beta, -beta + 1,
                                     ply + 1, stats, false, checkExtensionsLeft);
            if (stats.aborted) return 0;
            if (nullScore >= beta) {
                // null move. This reduces false cutoffs in zugzwang-prone lines.
                bool verified = true;
                if (depth >= 6) {
                    int verify = negamax(pos, side, depth - 1 - reduction,
                                          beta - 1, beta, ply, stats,
                                          false, checkExtensionsLeft);
                    if (stats.aborted) return 0;
                    verified = verify >= beta;
                }
                if (verified) {
                    ++stats.nullMoveCutoffs;
                    return nullScore;
                }
            }
        }
    }

    // ========================================
    // 2. GENERATE LEGAL MOVES
    // ========================================

    vector<Move> moves = getLegalMoves(pos, side);

    if (moves.empty()) {
        if (isInCheck(pos, side))
            return -MATE_SCORE + ply;

        return 0;
    }

    if (isFiftyMoveDraw(pos) ||
        isInsufficientMaterial(pos)) {
        return 0;
    }

    // ========================================
    // 3. MOVE ORDERING
    // ========================================

    orderingPosition = &pos;
    orderMoves(
        moves, hasTTMove ? &ttMove : nullptr, &stats, ply, side
    );

    Color nextSide =
        (side == WHITE) ? BLACK : WHITE;

    int bestScore = -SEARCH_INFINITY;

    Move bestMove{};
    bool hasBestMove = false;
    const uint64_t repetitionDrawsAtEntry = stats.repetitionDraws;

    // ========================================
    // 4. NEGAMAX + ALPHA-BETA
    // ========================================

    int moveIndex = 0;
    const bool parentInCheck = isInCheck(pos, side);
    for (Move& move : moves) {
        makeMove(pos, move, side);
        stats.repetitionPath.push_back(pos.zobristKey);

        const bool givesCheck = isInCheck(pos, nextSide);
        const bool quiet = isQuietMove(move);
        const bool extendCheck = givesCheck && checkExtensionsLeft > 0;
        int childDepth = depth - 1 + (extendCheck ? 1 : 0);
        const int childExtensionsLeft = checkExtensionsLeft - (extendCheck ? 1 : 0);
        int score;

        if (moveIndex == 0) {
            score = -negamax(pos, nextSide, childDepth,
                             -beta, -alpha, ply + 1, stats, true, childExtensionsLeft);
        } else {
            int reduction = 0;
            if (depth >= 3 && moveIndex >= 3 && quiet &&
                !parentInCheck && !givesCheck) {
                reduction = (moveIndex >= 8 && depth >= 5) ? 2 : 1;
            }
            score = -negamax(pos, nextSide, max(0, childDepth - reduction),
                             -alpha - 1, -alpha, ply + 1, stats, true, childExtensionsLeft);
            if (!stats.aborted && score > alpha && reduction > 0) {
                score = -negamax(pos, nextSide, childDepth,
                                 -alpha - 1, -alpha, ply + 1, stats, true, childExtensionsLeft);
            }
            if (!stats.aborted && score > alpha && score < beta) {
                score = -negamax(pos, nextSide, childDepth,
                                 -beta, -alpha, ply + 1, stats, true, childExtensionsLeft);
            }
        }

        stats.repetitionPath.pop_back();
        undoMove(pos, move, side);
        ++moveIndex;

        if (stats.aborted) {
            return 0;
        }

        if (score > bestScore) {
            bestScore = score;
            bestMove = move;
            hasBestMove = true;
        }

        if (score > alpha)
            alpha = score;

        if (alpha >= beta) {
            if (isQuietMove(move) && ply < MAX_SEARCH_PLY) {
                if (!killerValid[ply][0] || !sameMove(move, killerMoves[ply][0])) {
                    killerMoves[ply][1] = killerMoves[ply][0];
                    killerValid[ply][1] = killerValid[ply][0];
                    killerMoves[ply][0] = move;
                    killerValid[ply][0] = true;
                }
                int& h = historyScores[side][move.from][move.to];
                h = min(100000, h + depth * depth);
            }
            break;
        }
    }

    // ========================================
    // 5. STORE RESULT IN TRANSPOSITION TABLE
    // ========================================

    // Repetition draws depend on the path, not just this board. Avoid
    // caching a node whose subtree encountered a path-dependent repetition.
    if (stats.repetitionDraws > repetitionDrawsAtEntry) return bestScore;

    TTFlag flag;

    if (bestScore <= alphaOriginal) {
        flag = TT_UPPERBOUND;
    }
    else if (bestScore >= betaOriginal) {
        flag = TT_LOWERBOUND;
    }
    else {
        flag = TT_EXACT;
    }

    // Prefer keeping deeper entries for the same key.
    TTEntry& storeEntry = transpositionTable()[ttIndex];

if (storeEntry.key != key ||
    depth >= storeEntry.depth ||
    storeEntry.halfmoveClock != pos.halfmoveClock) {

    storeEntry.key = key;
    storeEntry.depth = depth;
    storeEntry.score = scoreToTT(bestScore, ply);
    storeEntry.halfmoveClock = pos.halfmoveClock;
    storeEntry.flag = flag;

    storeEntry.hasBestMove = hasBestMove;

    if (hasBestMove)
        storeEntry.bestMove = bestMove;
}

    return bestScore;
}



// Searches the root position and returns the best move.
string moveToString(const Move& move);

SearchResult searchAtDepth(Position& pos,
                           Color side,
                           int depth,
                           const Move* preferredMove = nullptr,
                           const vector<uint64_t>* gameHistory = nullptr,
                           int windowAlpha = -SEARCH_INFINITY,
                           int windowBeta = SEARCH_INFINITY) {

    SearchResult result;
    SearchStats stats;
    if (gameHistory && !gameHistory->empty()) stats.repetitionPath = *gameHistory;
    if (stats.repetitionPath.empty() || stats.repetitionPath.back() != pos.zobristKey)
        stats.repetitionPath.push_back(pos.zobristKey);

    stats.nodes++;

    vector<Move> moves = getLegalMoves(pos, side);

    if (moves.empty()) {
        result.score = isInCheck(pos, side) ? -MATE_SCORE : 0;
        result.nodes = stats.nodes;
        return result;
    }

    if (isFiftyMoveDraw(pos) || isInsufficientMaterial(pos)) {
        result.score = 0;
        result.nodes = stats.nodes;
        return result;
    }

    // Prioritise the previous iteration's best move.
    orderingPosition = &pos;
    orderMoves(moves, preferredMove, &stats, 0, side);

    Color nextSide = (side == WHITE) ? BLACK : WHITE;

    int alpha = windowAlpha;
    int beta = windowBeta;
    int bestScore = -SEARCH_INFINITY;

    int rootMoveIndex = 0;
    for (Move& move : moves) {
        makeMove(pos, move, side);
        stats.repetitionPath.push_back(pos.zobristKey);

        int score;
        if (rootMoveIndex == 0) {
            score = -negamax(pos, nextSide, depth - 1,
                             -beta, -alpha, 1, stats);
        } else {
            score = -negamax(pos, nextSide, depth - 1,
                             -alpha - 1, -alpha, 1, stats);
            if (!stats.aborted && score > alpha && score < beta)
                score = -negamax(pos, nextSide, depth - 1,
                                 -beta, -alpha, 1, stats);
        }

        stats.repetitionPath.pop_back();
        undoMove(pos, move, side);
        ++rootMoveIndex;

        if (stats.aborted) {
            result.completed = false;
            result.nodes = stats.nodes;
            result.ttHits = stats.ttHits;
            result.ttProbes = stats.ttProbes;
            result.ttCutoffs = stats.ttCutoffs;
            result.nullMoveCutoffs = stats.nullMoveCutoffs;
            return result;
        }

        if (!result.hasBestMove || score > bestScore) {
            bestScore = score;
            result.bestMove = move;
            result.hasBestMove = true;
        }

        if (score > alpha) {
            alpha = score;
        }

        if (alpha >= beta) {
            break;
        }
    }

    result.score = bestScore;
    result.nodes = stats.nodes;

    result.ttHits = stats.ttHits;
    result.ttProbes = stats.ttProbes;
    result.ttCutoffs = stats.ttCutoffs;
    result.nullMoveCutoffs = stats.nullMoveCutoffs;

    return result;
}

SearchResult searchBestMove(Position& pos,
                            Color side,
                            int maxDepth,
                            bool verbose = true,
                            bool uciOutput = false,
                            const vector<uint64_t>* gameHistory = nullptr) {

    SearchResult finalResult;
    const auto searchStart = chrono::steady_clock::now();

    // Keep a legal fallback in case stop arrives before depth 1 completes.
    vector<Move> rootMoves = getLegalMoves(pos, side);
    if (!rootMoves.empty()) {
        finalResult.bestMove = rootMoves.front();
        finalResult.hasBestMove = true;
        finalResult.score = evaluateForSide(pos, side);
    }

    // Start each independent root search with a clean table.
    // Entries remain available across all iterative-deepening depths.
    clearTranspositionTable();
    clearMoveHeuristics();

    if (maxDepth < 1) {
        return finalResult;
    }

    uint64_t totalNodes = 0;

    Move previousBestMove{};
    bool hasPreviousBestMove = false;

    // Search progressively deeper.
    for (int depth = 1; depth <= maxDepth; depth++) {

        if (verbose) {
            cout << "\nSearching depth " << depth << "...\n";
}

        const Move* preferredMove =
            hasPreviousBestMove ? &previousBestMove : nullptr;

        int aspiration = 35;
        int windowAlpha = (depth >= 4 && finalResult.hasBestMove)
            ? max(-SEARCH_INFINITY, finalResult.score - aspiration)
            : -SEARCH_INFINITY;
        int windowBeta = (depth >= 4 && finalResult.hasBestMove)
            ? min(SEARCH_INFINITY, finalResult.score + aspiration)
            : SEARCH_INFINITY;

        SearchResult iterationResult = searchAtDepth(
            pos, side, depth, preferredMove, gameHistory,
            windowAlpha, windowBeta);
        totalNodes += iterationResult.nodes;
        if (iterationResult.completed &&
            (iterationResult.score <= windowAlpha || iterationResult.score >= windowBeta)) {
            iterationResult = searchAtDepth(pos, side, depth, preferredMove,
                                            gameHistory, -SEARCH_INFINITY, SEARCH_INFINITY);
            totalNodes += iterationResult.nodes;
        }

        // Never publish a partially searched iteration. Its recursive nodes
        // also avoid TT stores when cancellation propagates upward.
        if (!iterationResult.completed) {
            break;
        }

        // Preserve the most recently completed iteration.
        finalResult = iterationResult;
        finalResult.nodes = totalNodes;

        if (!iterationResult.hasBestMove) {
            break;
        }

        previousBestMove = iterationResult.bestMove;
        hasPreviousBestMove = true;

        if (verbose && iterationResult.hasBestMove) {
        cout << "Depth: " << depth
        << " | Best move: " << moveToString(iterationResult.bestMove)
        << " | Evaluation: " << iterationResult.score
        << " cp"
        << " | Nodes: " << iterationResult.nodes
        << " | Total nodes: " << totalNodes
        << " | TT Hits: " << iterationResult.ttHits
        << " | TT Cutoffs: " << iterationResult.ttCutoffs
        << "\n";
    }

    if (uciOutput) {
        ostringstream info;
        info << "info depth " << depth
             << " score cp " << iterationResult.score
             << " nodes " << totalNodes;
        uciPrint(info.str());
    }

    }

    const auto searchEnd = chrono::steady_clock::now();
    finalResult.elapsedMs = chrono::duration<double, milli>(searchEnd - searchStart).count();
    const double seconds = max(0.000001, finalResult.elapsedMs / 1000.0);
    finalResult.nodesPerSecond = finalResult.nodes / seconds;
    finalResult.timePerNodeUs = finalResult.nodes ? (finalResult.elapsedMs * 1000.0 / finalResult.nodes) : 0.0;
    finalResult.ttHitRate = (finalResult.ttProbes ? 100.0 * finalResult.ttHits / finalResult.ttProbes : 0.0);
    finalResult.effectiveBranchingFactor = maxDepth > 0 ? pow(static_cast<double>(max<uint64_t>(1, finalResult.nodes)), 1.0 / maxDepth) : 0.0;
    if (verbose) {
        cout << "\nSEARCH PROFILE: " << fixed << setprecision(2)
             << finalResult.elapsedMs << " ms | " << finalResult.nodesPerSecond << " NPS | "
             << finalResult.timePerNodeUs << " us/node | TT hit rate " << finalResult.ttHitRate
             << "% | EBF " << finalResult.effectiveBranchingFactor
             << " | null cutoffs " << finalResult.nullMoveCutoffs << "\n";
    }
    return finalResult;
}


// Converts a square index into algebraic notation.
string squareToString(Square sq) {
    string result;

    result += static_cast<char>('a' + (static_cast<int>(sq) % 8));
    result += static_cast<char>('1' + (static_cast<int>(sq) / 8));

    return result;
}


// Converts a Move into coordinate notation (UCI-style).
string moveToString(const Move& move) {
    string result =
        squareToString(move.from) +
        squareToString(move.to);

    if (move.promotionPiece != -1) {

        switch (move.promotionPiece) {
            case QUEEN:  result += 'q'; break;
            case ROOK:   result += 'r'; break;
            case BISHOP: result += 'b'; break;
            case KNIGHT: result += 'n'; break;
        }
    }

    return result;
}

int runTests() {

    struct PerftTest {
        string name;
        string fen;
        vector<long long> expected;
    };

    vector<PerftTest> tests = {

        {
            "POSITION 1 - Starting Position",
            "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1",
            {20, 400, 8902, 197281, 4865609}
        },

        {
            "POSITION 2 - Kiwipete",
            "r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
            {48, 2039, 97862, 4085603}
        },

        {
            "POSITION 3 - En Passant / Checks",
            "8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
            {14, 191, 2812, 43238, 674624}
        },

        {
            "POSITION 4 - Castling / Promotions",
            "r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
            {6, 264, 9467, 422333}
        },

        {
            "POSITION 5 - Promotions / Checks",
            "rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
            {44, 1486, 62379, 2103487}
        },

        {
            "POSITION 6 - Complex Tactical Position",
            "r4rk1/1pp1qppp/p1np1n2/2b1p1B1/2B1P1b1/P1NP1N2/1PP1QPPP/R4RK1 w - - 0 10",
            {46, 2079, 89890, 3894594}
        }
    };

    int totalPassed = 0;
    int totalFailed = 0;

    for (const auto& test : tests) {

        cout << "\n========================================\n";
        cout << test.name << '\n';
        cout << "========================================\n";

        Position pos{};
        Color sideToMove;

        if (!parseFEN(pos, test.fen, sideToMove)) {
            cerr << "ERROR: Invalid FEN for " << test.name << '\n';
            return 1;
        }

        testZobrist(pos, sideToMove);

        for (size_t depth = 1; depth <= test.expected.size(); depth++) {

            long long actual = perft(depth, pos, sideToMove);
            long long expected = test.expected[depth - 1];

            bool passed = (actual == expected);

            cout << "Depth " << depth
                 << ": " << actual
                 << " | Expected: " << expected
                 << " | " << (passed ? "PASS" : "FAIL")
                 << '\n';

            if (passed)
                totalPassed++;
            else
                totalFailed++;
        }
    }

    // Repetition detector regression: two occurrences are not enough;
    // the third occurrence is a claimable threefold repetition.
    {
        SearchStats repetitionStats;
        repetitionStats.repetitionPath = {0x1234ULL, 0x5678ULL, 0x1234ULL};
        bool twoOccurrencesNotDraw = !isSearchRepetition(repetitionStats, 0x1234ULL);
        repetitionStats.repetitionPath.push_back(0x1234ULL);
        bool thirdOccurrenceDraw = isSearchRepetition(repetitionStats, 0x1234ULL);
        bool passed = twoOccurrencesNotDraw && thirdOccurrenceDraw;
        cout << "REPETITION REGRESSION: " << (passed ? "PASS" : "FAIL") << '\n';
        if (passed) ++totalPassed; else ++totalFailed;
    }

    {
        Position symmetric = createStartingPosition();
        bool passed = evaluate(symmetric) == 0;
        cout << "EVALUATION SYMMETRY: " << (passed ? "PASS" : "FAIL") << '\n';
        if (passed) ++totalPassed; else ++totalFailed;
    }

    // Tactical regression suite: mate-in-one, in-check evasions, and promotion.
    {
        Position matePos{}; Color mateSide;
        bool parsed = parseFEN(matePos,
            "7k/8/5KQ1/8/8/8/8/8 w - - 0 1", mateSide);
        SearchResult mate = parsed ? searchBestMove(matePos, mateSide, 2, false) : SearchResult{};
        bool passed = parsed && mate.hasBestMove && mate.score > MATE_SCORE - 10;
        cout << "TACTICAL MATE-IN-ONE: " << (passed ? "PASS" : "FAIL") << '\n';
        if (passed) ++totalPassed; else ++totalFailed;
    }
    {
        Position checkPos{}; Color checkSide;
        bool parsed = parseFEN(checkPos,
            "4k3/8/8/8/8/8/4r3/4K3 w - - 0 1", checkSide);
        vector<Move> evasions = parsed ? getLegalMoves(checkPos, checkSide) : vector<Move>{};
        bool passed = parsed && isInCheck(checkPos, checkSide) && !evasions.empty();
        for (Move m : evasions) {
            makeMove(checkPos, m, checkSide);
            passed = passed && !isInCheck(checkPos, checkSide);
            undoMove(checkPos, m, checkSide);
        }
        cout << "TACTICAL FORCED-EVASIONS: " << (passed ? "PASS" : "FAIL") << '\n';
        if (passed) ++totalPassed; else ++totalFailed;
    }
    {
        Position promoPos{}; Color promoSide;
        bool parsed = parseFEN(promoPos,
            "4k3/P7/8/8/8/8/8/4K3 w - - 0 1", promoSide);
        vector<Move> promoMoves = parsed ? getLegalMoves(promoPos, promoSide) : vector<Move>{};
        int promotions = 0;
        for (const Move& m : promoMoves) if (m.promotionPiece != -1) ++promotions;
        bool passed = parsed && promotions == 4;
        cout << "TACTICAL PASSED-PAWN PROMOTION: " << (passed ? "PASS" : "FAIL") << '\n';
        if (passed) ++totalPassed; else ++totalFailed;
    }
    {
        Position rookPos{}; Color rookSide;
        bool parsed = parseFEN(rookPos,
            "r3k3/8/8/8/8/8/8/Q3K2R w - - 0 1", rookSide);
        SearchResult result = parsed ? searchBestMove(rookPos, rookSide, 3, false) : SearchResult{};
        bool passed = parsed && result.hasBestMove &&
                      moveToString(result.bestMove) == "a1a8";
        cout << "TACTICAL HANGING-ROOK: " << (passed ? "PASS" : "FAIL") << '\n';
        if (passed) ++totalPassed; else ++totalFailed;
    }
    {
        Position forkPos{}; Color forkSide;
        bool parsed = parseFEN(forkPos,
            "r3k3/8/8/1N6/8/8/8/4K3 w - - 0 1", forkSide);
        SearchResult result = parsed ? searchBestMove(forkPos, forkSide, 4, false) : SearchResult{};
        bool passed = parsed && result.hasBestMove &&
                      moveToString(result.bestMove) == "b5c7";
        cout << "TACTICAL KNIGHT-FORK: " << (passed ? "PASS" : "FAIL") << '\n';
        if (passed) ++totalPassed; else ++totalFailed;
    }
    {
        Position seePos{}; Color seeSide;
        bool parsed = parseFEN(seePos,
            "q3k3/8/8/8/8/8/8/R3K3 w - - 0 1", seeSide);
        int seeValue = -100000;
        if (parsed) {
            for (const Move& m : getLegalMoves(seePos, seeSide))
                if (m.from == A1 && m.to == A8)
                    seeValue = staticExchangeEvaluation(seePos, m, seeSide);
        }
        bool passed = parsed && seeValue >= PIECE_VALUES[QUEEN];
        cout << "TACTICAL SEE-HANGING-QUEEN: " << (passed ? "PASS" : "FAIL") << '\n';
        if (passed) ++totalPassed; else ++totalFailed;
    }

    cout << "\n========================================\n";
    cout << "             FINAL SUMMARY\n";
    cout << "========================================\n";

    cout << "Tests passed: " << totalPassed << '\n';
    cout << "Tests failed: " << totalFailed << '\n';

    if (totalFailed == 0) {
        cout << "\nALL PERFT TESTS PASSED!\n";
    } else {
        cout << "\nSOME PERFT TESTS FAILED. INVESTIGATION REQUIRED.\n";
    }



// ============================================
// NEGAMAX SEARCH TEST
// ============================================

cout << "\n========================================\n";
cout << "          NEGAMAX SEARCH TEST\n";
cout << "========================================\n";

Position searchPos{};
Color searchSide;

string searchFen =
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

if (!parseFEN(searchPos, searchFen, searchSide)) {
    cerr << "Invalid search test FEN\n";
    return 1;
}

const int SEARCH_DEPTH = 4;

Position originalSearchPos = searchPos;
uint64_t originalHash = searchPos.zobristKey;

SearchResult searchResult =
    searchBestMove(searchPos, searchSide, SEARCH_DEPTH);

if (!positionsEqual(searchPos, originalSearchPos) ||
    searchPos.zobristKey != originalHash) {
    cout << "SEARCH POSITION RESTORATION: FAILED\n";
} else {
    cout << "SEARCH POSITION RESTORATION: PASSED\n";
}

cout << "Search depth: " << SEARCH_DEPTH << '\n';

if (searchResult.hasBestMove) {
    cout << "Best move: "
         << moveToString(searchResult.bestMove)
         << '\n';
} else {
    cout << "No legal move available.\n";
}

cout << "Evaluation: "
     << searchResult.score
     << " centipawns\n";

cout << "Nodes searched: "
     << searchResult.nodes
     << '\n';

cout << "========================================\n";


    cout << "========================================\n";

    return totalFailed == 0 ? 0 : 1;
}

// UCI LOOP
bool parseUCIMove(
    Position& pos,
    Color side,
    const string& moveText,
    Move& result
) {
    if (moveText.size() != 4 && moveText.size() != 5) {
        return false;
    }

    // Validate source and destination squares.
    if (moveText[0] < 'a' || moveText[0] > 'h' ||
        moveText[1] < '1' || moveText[1] > '8' ||
        moveText[2] < 'a' || moveText[2] > 'h' ||
        moveText[3] < '1' || moveText[3] > '8') {
        return false;
    }

    int fromFile = moveText[0] - 'a';
    int fromRank = moveText[1] - '1';

    int toFile = moveText[2] - 'a';
    int toRank = moveText[3] - '1';

    Square from = static_cast<Square>(fromRank * 8 + fromFile);
    Square to = static_cast<Square>(toRank * 8 + toFile);

    int promotionPiece = -1;

    if (moveText.size() == 5) {
        switch (tolower(moveText[4])) {
            case 'q': promotionPiece = QUEEN; break;
            case 'r': promotionPiece = ROOK; break;
            case 'b': promotionPiece = BISHOP; break;
            case 'n': promotionPiece = KNIGHT; break;
            default: return false;
        }
    }

    // Match against generated legal moves.
    vector<Move> legalMoves = getLegalMoves(pos, side);

    for (const Move& move : legalMoves) {
        if (move.from == from &&
            move.to == to &&
            move.promotionPiece == promotionPiece) {

            result = move;
            return true;
        }
    }

    return false;
}

bool handlePositionCommand(
    const string& line,
    Position& pos,
    Color& sideToMove,
    vector<uint64_t>& gameHistory
) {
    istringstream input(line);

    string command, mode;
    input >> command >> mode;

    Position newPos{};
    Color newSide;
    vector<uint64_t> newHistory;

    // ----------------------------------------
    // position startpos
    // ----------------------------------------
    if (mode == "startpos") {
        newPos = createStartingPosition();
        newSide = WHITE;
    }

    // ----------------------------------------
    // position fen <FEN>
    // ----------------------------------------
    else if (mode == "fen") {
        string placement, side, castle;
        string ep, halfmove, fullmove;

        if (!(input >> placement >> side >> castle
                    >> ep >> halfmove >> fullmove)) {
            return false;
        }

        string fen = placement + " " + side + " " +
                     castle + " " + ep + " " +
                     halfmove + " " + fullmove;

        if (!parseFEN(newPos, fen, newSide)) {
            return false;
        }
    }
    else {
        return false;
    }

    // Preserve every position in the actual game history for threefold detection.
    newHistory.push_back(newPos.zobristKey);

    // Optional move list.
    string nextToken;

    if (input >> nextToken) {
        if (nextToken != "moves") {
            return false;
        }

        string moveText;

        while (input >> moveText) {
            Move move;

            if (!parseUCIMove(
                    newPos,
                    newSide,
                    moveText,
                    move)) {
                return false;
            }

            makeMove(newPos, move, newSide);
            newSide = (newSide == WHITE) ? BLACK : WHITE;
            newHistory.push_back(newPos.zobristKey);
        }
    }

    // Commit only after the entire command is valid.
    pos = newPos;
    sideToMove = newSide;
    gameHistory = std::move(newHistory);

    return true;
}
struct GoLimits {
    int depth = 64;
    long long moveTimeMs = -1;
    long long whiteTimeMs = -1;
    long long blackTimeMs = -1;
    long long whiteIncrementMs = 0;
    long long blackIncrementMs = 0;
    long long movesToGo = 30;
    bool hasMovesToGo = false;
    bool valid = true;
    string error;
};

bool parseNonNegativeInteger(const string& token, long long& value) {
    try {
        size_t consumed = 0;
        long long parsed = stoll(token, &consumed);
        if (consumed != token.size() || parsed < 0) return false;
        value = parsed;
        return true;
    } catch (...) {
        return false;
    }
}

GoLimits parseGoLimits(const string& line) {
    GoLimits limits;
    istringstream input(line);
    string command, token;
    input >> command;

    while (input >> token) {
        if (token == "depth" || token == "movetime" ||
            token == "wtime" || token == "btime" ||
            token == "winc" || token == "binc" ||
            token == "movestogo") {
            string valueToken;
            long long value = 0;
            if (!(input >> valueToken) ||
                !parseNonNegativeInteger(valueToken, value)) {
                limits.valid = false;
                limits.error = "invalid or missing value for go " + token;
                return limits;
            }

            if (token == "depth") {
                if (value < 1 || value > 64) {
                    limits.valid = false;
                    limits.error = "depth must be between 1 and 64";
                    return limits;
                }
                limits.depth = static_cast<int>(value);
            } else if (token == "movetime") {
                if (value == 0) {
                    limits.valid = false;
                    limits.error = "movetime must be greater than zero";
                    return limits;
                }
                limits.moveTimeMs = value;
            } else if (token == "wtime") {
                limits.whiteTimeMs = value;
            } else if (token == "btime") {
                limits.blackTimeMs = value;
            } else if (token == "winc") {
                limits.whiteIncrementMs = value;
            } else if (token == "binc") {
                limits.blackIncrementMs = value;
            } else if (token == "movestogo") {
                if (value == 0) {
                    limits.valid = false;
                    limits.error = "movestogo must be greater than zero";
                    return limits;
                }
                limits.movesToGo = value;
                limits.hasMovesToGo = true;
            }
        } else if (token == "infinite") {
            // Search to the maximum supported depth until stop is received.
        } else {
            limits.valid = false;
            limits.error = "unsupported go parameter: " + token;
            return limits;
        }
    }

    return limits;
}

long long allocateClockTimeMs(const GoLimits& limits, Color side) {
    const long long remaining = side == WHITE
        ? limits.whiteTimeMs : limits.blackTimeMs;
    const long long increment = side == WHITE
        ? limits.whiteIncrementMs : limits.blackIncrementMs;

    const long long moves = limits.hasMovesToGo ? limits.movesToGo : 30;
    const long long reserve = min(50LL, max(1LL, remaining / 10));
    const long long usable = max(1LL, remaining - reserve);

    // Allocate roughly one moves-to-go share plus most of the increment.
    const long long base = remaining / max(1LL, moves);
    const long long incrementShare = (increment * 4) / 5;
    const long long desired = max(1LL, base + incrementShare);
    return min(desired, usable);
}

void setSearchDeadline(long long budgetMs) {
    const int64_t now = chrono::duration_cast<chrono::nanoseconds>(
        chrono::steady_clock::now().time_since_epoch()
    ).count();
    const int64_t duration = chrono::duration_cast<chrono::nanoseconds>(
        chrono::milliseconds(budgetMs)
    ).count();
    searchDeadlineNs.store(now + duration, memory_order_relaxed);
}

void uciLoop() {
    Position pos = createStartingPosition();
    Color sideToMove = WHITE;
    vector<uint64_t> gameHistory{pos.zobristKey};

    thread searchThread;

    auto stopAndJoinSearch = [&]() {
        if (searchThread.joinable()) {
            stopRequested.store(true, memory_order_relaxed);
            searchThread.join();
            searchDeadlineNs.store(0, memory_order_relaxed);
        }
    };

    string line;

    while (getline(cin, line)) {
        istringstream input(line);
        string command;
        input >> command;

        if (command.empty()) continue;

        if (command == "uci") {
            uciPrint("id name MARC");
            uciPrint("id author Swaraj Singh");
            uciPrint("uciok");
        }
        else if (command == "isready") {
            uciPrint("readyok");
        }
        else if (command == "position") {
            // The worker must finish before the shared game position changes.
            stopAndJoinSearch();

            if (handlePositionCommand(line, pos, sideToMove, gameHistory)) {
                uciPrint("info string position set successfully");
            } else {
                uciPrint("info string invalid position command");
            }
        }
        else if (command == "ucinewgame") {
            stopAndJoinSearch();
            pos = createStartingPosition();
            sideToMove = WHITE;
            gameHistory = {pos.zobristKey};
            clearTranspositionTable();
        }
        else if (command == "go") {
            // A new search replaces any previous search.
            stopAndJoinSearch();

            GoLimits limits = parseGoLimits(line);
            if (!limits.valid) {
                uciPrint("info string " + limits.error);
                continue;
            }

            long long timeBudgetMs = -1;
            if (limits.moveTimeMs > 0) {
                timeBudgetMs = limits.moveTimeMs;
            } else if (limits.whiteTimeMs >= 0 || limits.blackTimeMs >= 0) {
                const long long sideTime = sideToMove == WHITE
                    ? limits.whiteTimeMs : limits.blackTimeMs;
                if (sideTime < 0) {
                    uciPrint("info string both wtime and btime are required");
                    continue;
                }
                timeBudgetMs = allocateClockTimeMs(limits, sideToMove);
            }

            // Search a private snapshot. The main thread never mutates it.
            Position searchPosition = pos;
            Color searchSide = sideToMove;
            stopRequested.store(false, memory_order_relaxed);
            searchDeadlineNs.store(0, memory_order_relaxed);
            if (timeBudgetMs > 0) {
                setSearchDeadline(timeBudgetMs);
            }

            const int depth = limits.depth;
            const vector<uint64_t> searchHistory = gameHistory;
            searchThread = thread([searchPosition, searchSide, depth, searchHistory]() mutable {
                SearchResult result = searchBestMove(
                    searchPosition,
                    searchSide,
                    depth,
                    false,  // Disable human-readable output.
                    true,   // Enable UCI info output.
                    &searchHistory
                );

                if (result.hasBestMove) {
                    uciPrint("bestmove " + moveToString(result.bestMove));
                } else {
                    uciPrint("bestmove 0000");
                }
            });
        }
        else if (command == "stop") {
            stopAndJoinSearch();
        }
        else if (command == "quit") {
            stopAndJoinSearch();
            break;
        }
    }

    // Also stop cleanly if stdin closes (EOF).
    stopAndJoinSearch();
}

int main(int argc, char* argv[]) {
    if (argc == 2 && string(argv[1]) == "--test") {
        return runTests();
    }

    if (argc == 1) {
        uciLoop();
        return 0;
    }

    cerr << "Usage: ./build/marc [--test]\n";
    return 1;
}
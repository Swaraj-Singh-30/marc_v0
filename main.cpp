#include <iostream>
#include <cstdint>
#include <vector>
#include <sstream>
#include <cctype>
#include <unordered_map>
#include <stdexcept>

using namespace std;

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
};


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
                withoutKing |
                (1ULL << F1) |
                (1ULL << G1);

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
                withoutKing |
                (1ULL << D1) |
                (1ULL << C1);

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
                withoutKing |
                (1ULL << F8) |
                (1ULL << G8);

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
                withoutKing |
                (1ULL << D8) |
                (1ULL << C8);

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

    Bitboard fromBB = 1ULL << move.from;
    Bitboard toBB = 1ULL << move.to;

    Color enemy = (side == WHITE) ? BLACK : WHITE;

    int capturedSquare = static_cast<int>(move.to);

    // En-passant captures happen behind the destination square.
    if (move.type == EN_PASSANT) {
        capturedSquare += (side == WHITE) ? -8 : 8;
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
    int placedPiece =
        (move.promotionPiece != -1)
        ? move.promotionPiece
        : move.piece;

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

    // We make copies because popLeastSignificantBit mutates the bitboard
    Bitboard wp = pos.whitePawns;
    Bitboard wn = pos.whiteKnights;
    Bitboard wb = pos.whiteBishops;
    Bitboard wr = pos.whiteRooks;
    Bitboard wq = pos.whiteQueens;
    Bitboard wk = pos.whiteKing;

    Bitboard bp = pos.blackPawns;
    Bitboard bn = pos.blackKnights;
    Bitboard bb = pos.blackBishops;
    Bitboard br = pos.blackRooks;
    Bitboard bq = pos.blackQueens;
    Bitboard bk = pos.blackKing;

    // --- WHITE EVALUATION ---
    while (wp) { int sq = popLeastSignificantBit(wp); score += PIECE_VALUES[PAWN]   + PAWN_PST[sq]; }
    while (wn) { int sq = popLeastSignificantBit(wn); score += PIECE_VALUES[KNIGHT] + KNIGHT_PST[sq]; }
    while (wb) { int sq = popLeastSignificantBit(wb); score += PIECE_VALUES[BISHOP] + BISHOP_PST[sq]; }
    while (wr) { int sq = popLeastSignificantBit(wr); score += PIECE_VALUES[ROOK]   + ROOK_PST[sq]; }
    while (wq) { int sq = popLeastSignificantBit(wq); score += PIECE_VALUES[QUEEN]  + QUEEN_PST[sq]; }
    while (wk) { int sq = popLeastSignificantBit(wk); score += PIECE_VALUES[KING]   + KING_MIDDLE_PST[sq]; }

    // --- BLACK EVALUATION ---
    // Note: Black's squares must be flipped vertically (sq ^ 56) because tables are written from White's perspective
    while (bp) { int sq = popLeastSignificantBit(bp); score -= (PIECE_VALUES[PAWN]   + PAWN_PST[sq ^ 56]); }
    while (bn) { int sq = popLeastSignificantBit(bn); score -= (PIECE_VALUES[KNIGHT] + KNIGHT_PST[sq ^ 56]); }
    while (bb) { int sq = popLeastSignificantBit(bb); score -= (PIECE_VALUES[BISHOP] + BISHOP_PST[sq ^ 56]); }
    while (br) { int sq = popLeastSignificantBit(br); score -= (PIECE_VALUES[ROOK]   + ROOK_PST[sq ^ 56]); }
    while (bq) { int sq = popLeastSignificantBit(bq); score -= (PIECE_VALUES[QUEEN]  + QUEEN_PST[sq ^ 56]); }
    while (bk) { int sq = popLeastSignificantBit(bk); score -= (PIECE_VALUES[KING]   + KING_MIDDLE_PST[sq ^ 56]); }

    return score;
}


int main(){
    Position pos;
    Color sideToMove;

    string startFen =
    "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

    if (!parseFEN(pos, startFen, sideToMove)) {
        cerr << "Invalid FEN\n";
        return 1;
    }

    cout << "--- Starting Position Evaluation ---\n";
    cout << "Score: " << evaluate(pos) << " (Expected: 0)\n";
    // printBoard(pos);
    // cout << "PRINTING AFTER MOVING A PAWN\n";
    // moveWhitePawn(pos, E2, E4);
    // printBoard(pos);
    // White knights starting squares:
    // B1 = 1
    // G1 = 6

    // Bitboard whiteKnights = (1ULL << 1) |(1ULL << 6);
    // cout << "Knight attacks:\n";
    // Bitboard attacks = knightAttacks(whiteKnights);
    // printBitboard(attacks);

    // Bitboard whiteKing = (1ULL << 3) |(1ULL << 6);
    // cout << "King attacks:\n";
    // Bitboard attacks = kingAttacks(whiteKing);
    // printBitboard(attacks);

    // // 1. Test White Pawn Attacks (e.g., Pawn on D2)
    // Bitboard d2Pawn = (1ULL << D2);
    // cout << "White Pawn (D2) attacks:\n";
    // printBitboard(whitePawnAttacks(d2Pawn));

    // // 2. Test Bishop Attacks (e.g., Bishop on D4, with starting board blockers)
    // Square bishopSquare = D4;
    // cout << "Bishop on D4 attacks (considering starting position occupancy):\n";
    // Bitboard attacks = bishopAttacks(bishopSquare, pos.occupied);
    // printBitboard(attacks);

    // // 1. Test Rook Attacks from D4
    // Square rookSquare = D4;
    // cout << "Rook on D4 attacks:\n";
    // Bitboard rAttacks = rookAttacks(rookSquare, pos.occupied);
    // printBitboard(rAttacks);

    // // 2. Test Queen Attacks from D4
    // Square queenSquare = D4;
    // cout << "Queen on D4 attacks:\n";
    // Bitboard qAttacks = queenAttacks(queenSquare, pos.occupied);
    // printBitboard(qAttacks);

    // cout << "--- Starting Position ---\n";
    // printBoard(pos);

    // // 1. Generate all initial moves for White
    // vector<Move> whiteMoves = generateMoves(pos, WHITE);
    // cout << "Total legal/pseudo-legal moves for White: " << whiteMoves.size() << "\n\n";

    // // 2. Find and execute a specific move (E2 to E4)
    // Move e2e4;
    // bool found = false;
    // for (const auto& m : whiteMoves) {
    //     if (m.from == E2 && m.to == E4) {
    //         e2e4 = m;
    //         found = true;
    //         break;
    //     }
    // }

    // if (found) {
    //     cout << "Executing E2 -> E4...\n";
    //     makeMove(pos, e2e4, WHITE);
    //     printBoard(pos);
    // }
    // // 3. See what Black can do next
    // vector<Move> blackMoves = generateMoves(pos, BLACK);
    // cout << "Total legal/pseudo-legal moves for Black: " << blackMoves.size() << "\n";

    // string customFen = "4r1k1/8/8/8/8/8/8/4K3 w - - 0 1";

    // cout << "Parsing FEN...\n";
    // Color sideToMove = parseFEN(pos, customFen);
    
    // printBoard(pos);
    // cout << "Side to move: " << (sideToMove == WHITE ? "White" : "Black") << "\n\n";

    // // Test your legal move generator on this FEN
    // vector<Move> legalMoves = getLegalMoves(pos, sideToMove);
    // cout << "Total fully legal moves from this position: " << legalMoves.size() << "\n";


    // string customFen = "4r1k1/8/8/8/8/8/8/4K3 w - - 0 1";
    // Color sideToMove = parseFEN(pos, customFen);
    
    // cout << "Running Perft Tests...\n";
    // cout << "Depth 1 nodes: " << perft(1, pos, sideToMove) << " (Expected: 4)\n";
    // cout << "Depth 2 nodes: " << perft(2, pos, sideToMove) << "\n";
    // cout << "Depth 3 nodes: " << perft(3, pos, sideToMove) << "\n";

    // string customFen = "4r1k1/8/8/8/8/8/8/4K3 w - - 0 1";
    // Color sideToMove = parseFEN(pos, customFen);
    
    // cout << "Running Perft Tests...\n";
    // cout << "Depth 1 nodes: " << perft(1, pos, sideToMove) << " (Expected: 4)\n";
    // cout << "Depth 2 nodes: " << perft(2, pos, sideToMove) << " (Expected: 58)\n";
    // cout << "Depth 3 nodes: " << perft(3, pos, sideToMove) << "\n";

    // // 2. Test standard opening book tracking on normal positions
    // cout << "\nTesting Opening Book matching entries:\n";
    
    // string startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
    // checkStandardOpening(startFen);
    
    // string afterE4Fen = "rnbqkbnr/pppppppp/8/8/4P3/8/PPPP1PPP/RNBQKBNR b KQkq e3 0 1";
    // checkStandardOpening(afterE4Fen);


    //standard opening starting position
    // string startFen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";
    // Color sideToMove = parseFEN(pos, startFen);
    
    // cout << "Running Standard Start Position Perft Tests\n";
    // cout << "Depth 1 nodes: " << perft(1, pos, sideToMove) << " (Expected: 20)\n";
    // cout << "Depth 2 nodes: " << perft(2, pos, sideToMove) << " (Expected: 400)\n";
    // cout << "Depth 3 nodes: " << perft(3, pos, sideToMove) << " (Expected: 8902)\n";


    string whiteWinningFen =
    "rnb1kbnr/pppppppp/8/8/4Q3/8/PPPP1PPP/RNB1KBNR w KQkq - 0 1";

    if (!parseFEN(pos, whiteWinningFen, sideToMove)) {
        cerr << "Invalid FEN\n";
        return 1;
    }

    cout << "--- White Advantage Position Evaluation ---\n";
    cout << "Score: " << evaluate(pos) << " centipawns\n";

    return 0;
}
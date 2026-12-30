# MARC — C++ Chess Engine

**MARC** is a chess engine built from scratch in **C++17**, designed to explore the algorithms, data structures and search techniques behind computer chess.

The project implements a bitboard-based board representation, legal move generation, position evaluation and game-tree search. It supports the Universal Chess Interface (UCI) protocol, allowing it to play against other engines through compatible chess GUIs.

The primary goal of MARC is to understand and implement the core components of a chess engine while continuously improving its playing strength through testing, analysis and iteration.

---

## Features

### 1. Board Representation & Move Generation

- Bitboard-based board representation using 64-bit integers.
- Legal move generation for all six piece types.
- Move execution and undo functionality.
- Special move handling:
  - Kingside and queenside castling.
  - En passant.
  - Pawn promotion.
- FEN parsing for position setup.
- Attack detection and king-in-check detection.
- Zobrist hashing for position identification.
- Repetition and draw detection.

### 2. Search Algorithm

MARC uses a Negamax-based alpha-beta search with several optimizations to reduce the search space and improve move selection.

Implemented techniques include:

- Negamax with Alpha-Beta pruning.
- Iterative deepening.
- Transposition tables.
- Principal Variation Search (PVS).
- Late Move Reductions (LMR).
- Null-move pruning.
- Aspiration windows.
- Quiescence search.
- Check extensions.
- Static Exchange Evaluation (SEE).

### 3. Move Ordering

Efficient move ordering helps the search algorithm examine promising moves earlier, improving alpha-beta pruning.

Implemented heuristics:

- Transposition table move ordering.
- MVV-LVA (Most Valuable Victim – Least Valuable Attacker).
- Killer move heuristic.
- History heuristic.
- Static Exchange Evaluation.

### 4. Position Evaluation

MARC uses a handcrafted evaluation function to estimate the relative strength of a position.

Current evaluation factors include:

- Material balance.
- Piece-square tables.
- Pawn structure:
  - Doubled pawns.
  - Isolated pawns.
  - Passed pawns.
- King safety.
- Bishop pair.
- Piece development.
- Central control.
- Rook activity and open-file considerations.

The evaluation function is an ongoing area of development.

### 5. UCI Integration

MARC supports the **Universal Chess Interface (UCI)** protocol.

This allows it to communicate with compatible chess GUIs and other chess engines.

Supported functionality includes:

- UCI engine identification and configuration.
- Position setup using FEN and move sequences.
- Best-move generation.
- Time-controlled search.
- Search interruption and stop commands.
- Threaded search.
- Movetime and clock-based search controls.

---

## Testing & Validation

Correctness is essential in chess programming. MARC includes tests for move generation, board-state integrity, tactical scenarios and search behaviour.

### Perft Testing

Perft (Performance Test) is used to verify move-generation correctness by counting the number of legal positions reachable at a given depth.

**Starting Position**

| Depth | Expected Nodes |
|---|---:|
| 1 | 20 |
| 2 | 400 |
| 3 | 8,902 |
| 4 | 197,281 |
| 5 | 4,865,609 |

**Kiwipete Position**

| Depth | Expected Nodes |
|---|---:|
| 1 | 48 |
| 2 | 2,039 |
| 3 | 97,862 |
| 4 | 4,085,603 |

Both benchmark positions have passed the corresponding perft checks.

### Current Test Results

- **34 tests passed**
- **0 tests failed**
- Starting-position perft checks passed.
- Kiwipete perft checks passed.
- Zobrist hashing consistency checks passed.
- Tactical and search-state regression tests included.

These tests validate important aspects of engine correctness; they do not independently establish playing strength.

---

## Tech Stack

| Component | Technology |
|---|---|
| Language | C++17 |
| Board Representation | Bitboards |
| Build System | CMake |
| Search | Negamax + Alpha-Beta |
| Hashing | Zobrist Hashing |
| Engine Communication | UCI Protocol |
| Testing | Custom test suite and Perft |

---

## Building MARC

### Prerequisites

- C++17-compatible compiler.
- CMake.
- Make or another supported build tool.

### Build Instructions

Clone the repository:

```bash
git clone https://github.com/Swaraj-Singh-30/marc_v0.git
cd marc_v0
```

Configure the project:

```bash
cmake -B build
```

Compile:

```bash
cmake --build build -j
```

### Running the Engine

```bash
./build/marc
```

MARC starts in UCI mode and can communicate with compatible chess GUIs.

### Running Tests

```bash
./build/marc --test
```

---

## Playing Against MARC

MARC can be used with UCI-compatible chess interfaces such as:

- [Cute Chess](https://github.com/cutechess/cutechess)
- [Arena Chess GUI](http://www.playwitharena.de/)
- Other GUIs supporting the UCI protocol.

It can also be used in engine-vs-engine matches for testing and development.

---

## Development Roadmap

MARC is an ongoing project. Current development focuses on improving search quality, tactical reliability and positional evaluation.

### Completed

- [x] Bitboard-based board representation.
- [x] Legal move generation.
- [x] Special chess moves.
- [x] Make/undo move functionality.
- [x] FEN parsing.
- [x] Zobrist hashing.
- [x] Negamax and Alpha-Beta pruning.
- [x] Iterative deepening.
- [x] Transposition tables.
- [x] PVS and LMR.
- [x] Null-move pruning.
- [x] Quiescence search.
- [x] Move ordering heuristics.
- [x] Handcrafted position evaluation.
- [x] UCI protocol integration.
- [x] Draw and repetition detection.
- [x] Perft and regression testing.

### In Progress

- [ ] Improve tactical reliability and threat recognition.
- [ ] Refine king-safety evaluation.
- [ ] Investigate and improve piece-square table evaluation.
- [ ] Improve search efficiency and move ordering.
- [ ] Expand tactical regression coverage.
- [ ] Benchmark playing strength across controlled engine matches.

### Future Possibilities

- [ ] Opening book integration.
- [ ] Syzygy endgame tablebase integration.
- [ ] More advanced evaluation techniques.
- [ ] Further search optimizations.

---

## Playing Strength

MARC is still under active development, and its playing strength is being evaluated through engine-vs-engine matches.

Match results are useful for identifying tactical weaknesses and measuring progress, but a small number of games is not sufficient to establish a reliable Elo rating.

The focus is on improving the engine through reproducible testing and analysis rather than making unsupported strength claims.

---

## Why I Built This

I wanted to understand what actually happens inside a chess engine.

Not just how to make it choose a move, but how board representations, bitwise operations, hashing, search algorithms and evaluation functions work together to make decisions.

Building MARC has been an exercise in implementing these concepts, debugging edge cases, validating correctness and learning how seemingly small improvements can affect the behaviour of an entire search engine.

**Built with C++17.**

[View Source Code on GitHub](https://github.com/Swaraj-Singh-30/marc_v0)
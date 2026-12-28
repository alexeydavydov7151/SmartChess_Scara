#include "checkers.h"

#include <algorithm>
#include <cassert>
#include <istream>

namespace {

constexpr Cell diagonals[] = {{-1, -1}, {-1, 1}, {1, -1}, {1, 1}};
constexpr int searchDepth = 4;
constexpr int winScore = 100;
constexpr int scoreLimit = 1000;

bool inside(Cell cell) {
    return cell.row >= 0 && cell.row < boardSize && cell.col >= 0 && cell.col < boardSize;
}

Cell step(Cell cell, Cell direction) {
    return {cell.row + direction.row, cell.col + direction.col};
}

bool emptyAt(const Board& board, Cell cell) {
    return inside(cell) && board[cell.row][cell.col] == Piece::empty;
}

bool belongsTo(Piece piece, Color color) {
    if (color == Color::white) {
        return piece == Piece::whiteMan || piece == Piece::whiteKing;
    }
    return piece == Piece::blackMan || piece == Piece::blackKing;
}

Piece promote(Piece piece, Cell landing) {
    if (piece == Piece::whiteMan && landing.row == 0) {
        return Piece::whiteKing;
    }
    if (piece == Piece::blackMan && landing.row == boardSize - 1) {
        return Piece::blackKing;
    }
    return piece;
}

void findCaptures(const Board& board, Color opponent, Move& move, std::vector<Move>& moves) {
    const Cell current = move.path.back();
    const Piece movingPiece = move.finalPiece;
    bool canContinue = false;

    for (Cell direction : diagonals) {
        Cell target = step(current, direction);
        if (isKing(movingPiece)) {
            while (emptyAt(board, target)) {
                target = step(target, direction);
            }
        }

        if (!inside(target) || !belongsTo(board[target.row][target.col], opponent)) {
            continue;
        }

        // Captured pieces block the diagonals until the whole move is over.
        if (std::find(move.captured.begin(), move.captured.end(), target) != move.captured.end()) {
            continue;
        }

        Cell landing = step(target, direction);
        while (emptyAt(board, landing)) {
            canContinue = true;
            move.path.push_back(landing);
            move.captured.push_back(target);
            move.finalPiece = promote(movingPiece, landing);

            findCaptures(board, opponent, move, moves);

            move.path.pop_back();
            move.captured.pop_back();
            move.finalPiece = movingPiece;
            if (!isKing(movingPiece)) {
                break;
            }
            landing = step(landing, direction);
        }
    }

    if (!canContinue && !move.captured.empty()) {
        moves.push_back(move);
    }
}

void addQuietMoves(const Board& board, Color color, Cell start, std::vector<Move>& moves) {
    const Piece piece = board[start.row][start.col];
    const int forward = color == Color::white ? -1 : 1;
    for (Cell direction : diagonals) {
        if (!isKing(piece) && direction.row != forward) {
            continue;
        }

        Cell landing = step(start, direction);
        while (emptyAt(board, landing)) {
            moves.push_back({{start, landing}, {}, promote(piece, landing)});
            if (!isKing(piece)) {
                break;
            }
            landing = step(landing, direction);
        }
    }
}

int materialScore(const Position& position) {
    int score = 0;
    for (const auto& row : position.board) {
        for (Piece piece : row) {
            if (piece != Piece::empty) {
                const int value = isKing(piece) ? 3 : 1;
                score += belongsTo(piece, position.turn) ? value : -value;
            }
        }
    }
    return score;
}

int searchScore(const Position& position, int depth, int alpha, int beta) {
    const auto moves = legalMoves(position);
    if (moves.empty()) {
        return -winScore - depth;
    }
    if (depth == 0) {
        return materialScore(position);
    }

    int bestScore = -scoreLimit;
    for (const Move& move : moves) {
        // The next position is scored from the opponent's point of view.
        const int score = -searchScore(afterMove(position, move), depth - 1, -beta, -alpha);
        bestScore = std::max(bestScore, score);
        alpha = std::max(alpha, score);
        if (alpha >= beta) {
            break;
        }
    }
    return bestScore;
}

}  // namespace

bool operator==(Cell left, Cell right) {
    return left.row == right.row && left.col == right.col;
}

Position initialPosition() {
    Position position{{}, Color::white};
    for (int row = 0; row < boardSize; ++row) {
        for (int col = 0; col < boardSize; ++col) {
            if ((row + col) % 2 == 0) {
                continue;
            }
            if (row < 3) {
                position.board[row][col] = Piece::blackMan;
            }
            if (row >= boardSize - 3) {
                position.board[row][col] = Piece::whiteMan;
            }
        }
    }
    return position;
}

Color otherColor(Color color) {
    return color == Color::white ? Color::black : Color::white;
}

bool isKing(Piece piece) {
    return piece == Piece::whiteKing || piece == Piece::blackKing;
}

std::vector<Move> legalMoves(const Position& position) {
    std::vector<Move> captures;
    std::vector<Move> quietMoves;
    for (int row = 0; row < boardSize; ++row) {
        for (int col = 0; col < boardSize; ++col) {
            const Piece piece = position.board[row][col];
            if (!belongsTo(piece, position.turn)) {
                continue;
            }

            const Cell start{row, col};
            Board stationaryPieces = position.board;
            stationaryPieces[row][col] = Piece::empty;
            Move move{{start}, {}, piece};
            findCaptures(stationaryPieces, otherColor(position.turn), move, captures);
            addQuietMoves(position.board, position.turn, start, quietMoves);
        }
    }
    if (!captures.empty()) {
        return captures;
    }
    return quietMoves;
}

Move chooseBestMove(const Position& position, const std::vector<Move>& moves) {
    assert(!moves.empty());
    const Move* bestMove = &moves.front();
    int bestScore = -scoreLimit;
    for (const Move& move : moves) {
        const int score = -searchScore(afterMove(position, move), searchDepth - 1, -scoreLimit, -bestScore);
        if (score > bestScore) {
            bestScore = score;
            bestMove = &move;
        }
    }
    return *bestMove;
}

Position afterMove(Position position, const Move& move) {
    const Cell start = move.path.front();
    const Cell finish = move.path.back();
    position.board[start.row][start.col] = Piece::empty;
    for (Cell cell : move.captured) {
        position.board[cell.row][cell.col] = Piece::empty;
    }
    position.board[finish.row][finish.col] = move.finalPiece;
    position.turn = otherColor(position.turn);
    return position;
}

Occupancy occupiedCells(const Board& board) {
    Occupancy occupied{};
    for (int row = 0; row < boardSize; ++row) {
        for (int col = 0; col < boardSize; ++col) {
            occupied[row][col] = board[row][col] != Piece::empty;
        }
    }
    return occupied;
}

std::optional<Occupancy> readOccupancy(std::istream& input) {
    Occupancy occupied{};
    for (auto& row : occupied) {
        std::string line;
        if (!(input >> line) || line.size() != boardSize) {
            return std::nullopt;
        }
        for (int col = 0; col < boardSize; ++col) {
            if (line[col] != '0' && line[col] != '1') {
                return std::nullopt;
            }
            row[col] = line[col] == '1';
        }
    }
    std::string extra;
    if (input >> extra) {
        return std::nullopt;
    }
    return occupied;
}

std::vector<Move> matchingMoves(const Position& position,
                                const std::vector<Move>& moves,
                                const Occupancy& observed) {
    std::vector<Move> matches;
    for (const Move& move : moves) {
        if (occupiedCells(afterMove(position, move).board) == observed) {
            matches.push_back(move);
        }
    }
    return matches;
}

std::string cellName(Cell cell) {
    return {static_cast<char>('a' + cell.col), static_cast<char>('8' - cell.row)};
}

std::string moveName(const Move& move) {
    std::string name = cellName(move.path.front());
    for (std::size_t index = 1; index < move.path.size(); ++index) {
        name += move.captured.empty() ? '-' : ':';
        name += cellName(move.path[index]);
    }
    return name;
}

const Position& Game::position() const {
    return history.back();
}

void Game::play(const Move& move) {
    const Cell start = move.path.front();
    if (move.captured.empty() && isKing(position().board[start.row][start.col])) {
        ++quietKingTurns;
    } else {
        quietKingTurns = 0;
    }
    history.push_back(afterMove(position(), move));
}

bool Game::isDraw() const {
    if (quietKingTurns >= 30) {
        return true;
    }

    const Position& current = position();
    int repeats = 0;
    for (const Position& previous : history) {
        if (previous.turn == current.turn && previous.board == current.board) {
            ++repeats;
        }
    }
    return repeats >= 3;
}

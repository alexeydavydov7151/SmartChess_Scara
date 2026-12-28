#ifndef CHECKERS_H
#define CHECKERS_H

#include <array>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

constexpr int boardSize = 8;

enum class Color { white, black };
enum class Piece { empty, whiteMan, whiteKing, blackMan, blackKing };

struct Cell {
    int row;
    int col;
};

bool operator==(Cell left, Cell right);

using Board = std::array<std::array<Piece, boardSize>, boardSize>;
using Occupancy = std::array<std::array<bool, boardSize>, boardSize>;

struct Move {
    std::vector<Cell> path;
    std::vector<Cell> captured;
    Piece finalPiece;
};

struct Position {
    Board board;
    Color turn;
};

Position initialPosition();
Color otherColor(Color color);
bool isKing(Piece piece);
std::vector<Move> legalMoves(const Position& position);
// moves must be the nonempty list returned by legalMoves for position.
Move chooseBestMove(const Position& position, const std::vector<Move>& moves);
Position afterMove(Position position, const Move& move);
Occupancy occupiedCells(const Board& board);
std::optional<Occupancy> readOccupancy(std::istream& input);
std::vector<Move> matchingMoves(const Position& position,
                                const std::vector<Move>& moves,
                                const Occupancy& observed);
std::string cellName(Cell cell);
std::string moveName(const Move& move);

class Game {
public:
    const Position& position() const;
    void play(const Move& move);
    bool isDraw() const;

private:
    std::vector<Position> history{initialPosition()};
    int quietKingTurns = 0;
};

#endif

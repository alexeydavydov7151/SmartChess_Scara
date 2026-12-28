#include "checkers.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <string>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

const char* colorName(Color color) {
    return color == Color::white ? "белые" : "чёрные";
}

char pieceSymbol(Piece piece) {
    switch (piece) {
        case Piece::whiteMan:  return 'w';
        case Piece::whiteKing: return 'W';
        case Piece::blackMan:  return 'b';
        case Piece::blackKing: return 'B';
        case Piece::empty:     return '.';
    }
    return '.';
}

void printBoard(const Board& board, const Move* highlighted = nullptr) {
    std::cout << "\n    a  b  c  d  e  f  g  h\n";
    for (int row = 0; row < boardSize; ++row) {
        std::cout << ' ' << boardSize - row << ' ';
        for (int col = 0; col < boardSize; ++col) {
            const Cell cell{row, col};
            const bool highlight = highlighted &&
                (std::find(highlighted->path.begin(), highlighted->path.end(), cell) != highlighted->path.end() ||
                 std::find(highlighted->captured.begin(), highlighted->captured.end(), cell) != highlighted->captured.end());
            const char symbol = pieceSymbol(board[row][col]);
            std::cout << (highlight ? '[' : ' ') << symbol << (highlight ? ']' : ' ');
        }
        std::cout << '\n';
    }
    std::cout << '\n';
}

bool readLine(std::string& line) {
    return std::getline(std::cin, line) && line != "q";
}

bool playFromKeyboard(Game& game, const std::vector<Move>& moves) {
    std::cout << "Ходят " << colorName(game.position().turn) << ". Допустимые ходы\n";
    for (const Move& move : moves) {
        std::cout << moveName(move) << ' ';
    }
    std::cout << '\n';

    while (true) {
        std::cout << "Введите ход из списка или q для выхода.\n> ";
        std::string input;
        if (!readLine(input)) {
            return false;
        }
        for (const Move& move : moves) {
            if (input == moveName(move)) {
                game.play(move);
                return true;
            }
        }
        std::cout << "Этот ход недопустим.\n";
    }
}

std::optional<Occupancy> readMapFile(const std::string& path) {
    std::ifstream file(std::filesystem::u8path(path));
    return readOccupancy(file);
}

bool recognizeBlackMove(Game& game, const std::vector<Move>& moves) {
    while (true) {
        std::cout << "Введите путь к карте доски после хода чёрных или q для выхода.\n> ";
        std::string path;
        if (!readLine(path)) {
            return false;
        }
        const auto observed = readMapFile(path);
        if (!observed) {
            std::cout << "Не удалось прочитать карту. Нужны восемь строк по восемь цифр 0 или 1.\n";
            continue;
        }
        const auto matches = matchingMoves(game.position(), moves, *observed);
        if (matches.empty()) {
            std::cout << "Карта не соответствует допустимому ходу.\n";
            continue;
        }
        if (matches.size() > 1) {
            std::cout << "Карте соответствуют несколько допустимых ходов.\n";
            continue;
        }

        const Move& move = matches.front();
        printBoard(afterMove(game.position(), move).board, &move);
        std::cout << "Найден ход " << moveName(move) << ".\n";
        while (true) {
            std::cout << "Подтвердить (y) или отклонить (n)?\n> ";
            std::string answer;
            if (!readLine(answer)) {
                return false;
            }
            if (answer == "y") {
                game.play(move);
                return true;
            }
            if (answer == "n") {
                break;
            }
        }
    }
}

bool simulateRobotMove(Game& game, const Move& move) {
    std::cout << "Ход SCARA " << moveName(move) << ".\n";
    if (!move.captured.empty()) {
        std::cout << "Снять шашки с клеток";
        for (Cell cell : move.captured) {
            std::cout << ' ' << cellName(cell);
        }
        std::cout << ".\n";
    }

    const auto expected = occupiedCells(afterMove(game.position(), move).board);
    while (true) {
        std::cout << "Для проверки введите путь к карте после хода SCARA. "
                     "Enter имитирует правильный результат, q завершает игру.\n> ";
        std::string path;
        if (!readLine(path)) {
            return false;
        }
        if (!path.empty()) {
            const auto observed = readMapFile(path);
            if (!observed) {
                std::cout << "Не удалось прочитать карту.\n";
                continue;
            }
            if (*observed != expected) {
                std::cout << "Расстановка отличается от ожидаемой. Проверьте доску и повторите проверку.\n";
                continue;
            }
        }
        game.play(move);
        return true;
    }
}

}  // namespace

int main(int argc, char* argv[]) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
    const bool simulation = argc == 2 && std::string(argv[1]) == "--simulate";
    if (argc > 1 && !simulation) {
        std::cout << "checkers запускает игру для двоих.\n"
                     "checkers --simulate запускает имитацию камеры и SCARA.\n";
        return 1;
    }

    Game game;
    std::cout << "Русские шашки. w и b — шашки, W и B — дамки.\n";
    while (true) {
        const Position& position = game.position();
        printBoard(position.board);
        const auto moves = legalMoves(position);
        if (moves.empty()) {
            std::cout << "Победили " << colorName(otherColor(position.turn)) << ".\n";
            break;
        }
        if (game.isDraw()) {
            std::cout << "Ничья.\n";
            break;
        }

        bool played;
        if (!simulation) {
            played = playFromKeyboard(game, moves);
        } else if (position.turn == Color::white) {
            played = simulateRobotMove(game, chooseBestMove(position, moves));
        } else {
            played = recognizeBlackMove(game, moves);
        }
        if (!played) {
            break;
        }
    }
}

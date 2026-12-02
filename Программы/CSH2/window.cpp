#include "camera.h"
#include "checkers.h"
#include "deepseek.h"
#include "photo_board.h"
#include "scara.h"

#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <future>
#include <memory>
#include <thread>
#include <utility>

namespace {

constexpr int boardLeft = 46;
constexpr int boardTop = 94;
constexpr int cellSize = 55;
constexpr int panelLeft = 527;
constexpr UINT_PTR backgroundTimer = 1;

enum Button {
    loadApiPhoto = 1, loadMap, setPhotoCalibration, loadBoardPhoto, confirmMove, rejectMove,
    simulateResult, takeCameraPicture, setCameraCalibration, newGame, stopScara, sendScaraMove
};
enum class CameraPurpose { observation, emptyBoard, startingBoard };
enum class ScaraAction { check, home, gameMove, manualControl, stop };

struct Session {
    Game game;
    std::vector<Move> moves;
    std::optional<Move> candidate;
    std::optional<Move> robotMove;
    std::wstring status;
    std::vector<Cell> manualPath;
    bool started = false;
    bool candidateFromCamera = false;
    bool awaitingRobotCheck = false;
    bool scaraFailed = false;
};

Session manualSession;
Session automaticSession;
bool manualMode = true;
bool scaraMode = false;
std::shared_ptr<const PhotoCalibration> calibration;
std::optional<PhotoCalibration> virtualCalibration;
std::optional<PhotoCalibration> cameraCalibration;
std::optional<Photo> emptyCameraBoard;
std::future<DeepSeekResult> deepSeekTask;
std::future<CameraFrame> cameraTask;
ScaraSettings scaraSettings = loadScaraSettings(scaraSettingsPath());
ScaraPort scaraPort;
std::wstring connectedPort;
std::wstring homedPort;
std::wstring scaraStatus = L"Выберите COM-порт, сохраните его и проверьте связь.";
std::future<ScaraResult> scaraTask;
std::atomic_bool stopRequested{false};
ScaraAction scaraAction = ScaraAction::home;
bool closeAfterScara = false;
CameraPurpose cameraPurpose = CameraPurpose::observation;

Session& session() {
    return manualMode ? manualSession : automaticSession;
}

HWND deepSeekButton;
HWND loadButton;
HWND calibrationButton;
HWND photoButton;
HWND confirmButton;
HWND rejectButton;
HWND simulateButton;
HWND modeTabs;
HWND cameraButton;
HWND cameraSetupButton;
HWND newGameButton;
HWND scaraPanel;
HWND scaraStopButton;
HWND scaraMoveButton;

std::wstring wide(const std::string& text) {
    return std::wstring(text.begin(), text.end());
}

bool isRobotTurn() {
    return session().game.position().turn == Color::white;
}

bool gameFinished() {
    return session().moves.empty() || session().game.isDraw();
}

bool busy() {
    return deepSeekTask.valid() || cameraTask.valid() || scaraTask.valid();
}

void refresh(HWND window) {
    const bool waitingForObservation = !gameFinished() && !session().candidate && !busy();
    for (HWND control : {cameraButton, cameraSetupButton, deepSeekButton, loadButton,
                         calibrationButton, photoButton, simulateButton, scaraStopButton, scaraMoveButton}) {
        ShowWindow(control, manualMode || scaraMode ? SW_HIDE : SW_SHOWNA);
    }
    for (HWND control : {confirmButton, rejectButton, newGameButton}) {
        ShowWindow(control, scaraMode ? SW_HIDE : SW_SHOWNA);
    }
    ShowWindow(scaraPanel, scaraMode ? SW_SHOWNA : SW_HIDE);
    MoveWindow(confirmButton, panelLeft, manualMode ? 237 : 465, 233, 34, FALSE);
    MoveWindow(rejectButton, panelLeft, manualMode ? 277 : 505, 233, 34, FALSE);
    MoveWindow(newGameButton, panelLeft, manualMode ? 317 : 585, 233, 34, FALSE);
    EnableWindow(modeTabs, !busy());
    EnableWindow(cameraButton, waitingForObservation && cameraCalibration.has_value());
    EnableWindow(cameraSetupButton, waitingForObservation);
    SetWindowTextW(cameraSetupButton, emptyCameraBoard ? L"Снять начальную расстановку" : L"Снять пустую доску");
    EnableWindow(deepSeekButton, waitingForObservation);
    EnableWindow(loadButton, waitingForObservation);
    EnableWindow(calibrationButton, waitingForObservation);
    EnableWindow(photoButton, waitingForObservation && calibration);
    EnableWindow(confirmButton, session().candidate.has_value());
    EnableWindow(rejectButton, session().candidate.has_value());
    const bool mayMove = waitingForObservation && session().robotMove && !session().awaitingRobotCheck;
    const bool connected = !scaraSettings.port.empty() && connectedPort == scaraSettings.port;
    const bool homed = connected && homedPort == scaraSettings.port;
    const bool canStop = scaraTask.valid() || (!busy() && !connectedPort.empty());
    EnableWindow(simulateButton, mayMove);
    EnableWindow(scaraMoveButton, mayMove && homed);
    EnableWindow(scaraStopButton, canStop);
    updateScaraPanel(busy(), connected, homed, canStop, scaraStatus);
    EnableWindow(newGameButton, !busy());
    InvalidateRect(window, nullptr, TRUE);
}

void beginTurn(HWND window) {
    session().started = true;
    session().moves = legalMoves(session().game.position());
    session().candidate.reset();
    session().robotMove.reset();
    session().manualPath.clear();
    session().candidateFromCamera = false;
    session().awaitingRobotCheck = false;
    session().scaraFailed = false;
    if (session().moves.empty()) {
        session().status = isRobotTurn() ? L"Победили чёрные." : L"Победили белые.";
    } else if (session().game.isDraw()) {
        session().status = L"Ничья.";
    } else if (isRobotTurn()) {
        session().robotMove = chooseBestMove(session().game.position(), session().moves);
        session().status = L"Проверьте доску после хода белых. Для пробного запуска можно имитировать результат.";
    } else {
        session().status = manualMode ? L"Выберите чёрную шашку и клетку назначения."
                                      : L"Сделайте ход чёрных и снимите доску.";
    }
    refresh(window);
}

std::wstring chooseFile(HWND window, const wchar_t* title, const wchar_t* filter) {
    wchar_t path[MAX_PATH]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = window;
    dialog.lpstrFile = path;
    dialog.nMaxFile = MAX_PATH;
    dialog.lpstrTitle = title;
    dialog.lpstrFilter = filter;
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog)) {
        return {};
    }
    return path;
}

void checkObservedBoard(HWND window, const Occupancy& observed, bool fromCamera = false) {
    session().manualPath.clear();
    const Position& position = session().game.position();
    if (session().robotMove) {
        if (occupiedCells(afterMove(position, *session().robotMove).board) == observed) {
            session().game.play(*session().robotMove);
            beginTurn(window);
            return;
        }
        if (session().scaraFailed && occupiedCells(position.board) == observed) {
            session().awaitingRobotCheck = false;
            session().scaraFailed = false;
            session().status = L"Исходное положение подтверждено. Выполните HOME перед повторной отправкой хода.";
        } else {
            session().status = L"Положение после хода SCARA отличается от ожидаемого. Проверьте доску и повторите проверку.";
        }
    } else {
        const auto matches = matchingMoves(position, session().moves, observed);
        if (matches.size() == 1) {
            session().candidate = matches.front();
            session().candidateFromCamera = fromCamera;
            session().status = L"Найден ход " + wide(moveName(*session().candidate)) + L". Подтвердите или отклоните его.";
        } else if (matches.empty()) {
            session().status = manualMode ? L"По снимку не удалось найти ход. Введите ход ещё раз."
                                          : L"Положение не соответствует допустимому ходу. Сделайте новый снимок.";
        } else {
            session().status = manualMode ? L"Снимок соответствует нескольким ходам. Выберите другой ход."
                                          : L"Положению соответствуют несколько допустимых ходов. Сделайте новый снимок.";
        }
    }
    refresh(window);
}

void loadBoard(HWND window) {
    const auto path = chooseFile(window, L"Выберите карту доски", L"Карты доски (*.txt)\0*.txt\0Все файлы\0*.*\0");
    if (path.empty()) {
        return;
    }
    std::ifstream file{std::filesystem::path(path)};
    const auto observed = readOccupancy(file);
    if (observed) {
        checkObservedBoard(window, *observed);
    } else {
        session().status = L"Не удалось прочитать карту. Нужны восемь строк по восемь цифр 0 или 1.";
        refresh(window);
    }
}

std::optional<Occupancy> recognizeLocally(const std::wstring& path, const PhotoCalibration& reference) {
    const auto photo = loadPhoto(path.c_str());
    if (!photo) {
        return std::nullopt;
    }
    return measurePhoto(reference, *photo);
}

DeepSeekResult comparePhotoMaps(DeepSeekResult deepSeek, const std::optional<Occupancy>& local) {
    if (!deepSeek.occupied || deepSeek.occupied == local) {
        return deepSeek;
    }
    if (!local) {
        return {{}, L"Локальный анализ не смог проверить снимок. Проверьте ракурс и размеры кадра."};
    }

    std::wstring message = L"DeepSeek и локальный анализ разошлись.\n";
    int differences = 0;
    for (int row = 0; row < boardSize; ++row) {
        for (int col = 0; col < boardSize; ++col) {
            const bool remoteCell = (*deepSeek.occupied)[row][col];
            const bool localCell = (*local)[row][col];
            if (remoteCell == localCell) {
                continue;
            }
            ++differences;
            if (differences <= 3) {
                message += wide(cellName({row, col})) + L" (DeepSeek " + (remoteCell ? L"1" : L"0") +
                           L", локально " + (localCell ? L"1" : L"0") + L").\n";
            }
        }
    }
    if (differences > 3) {
        message += L"Других расхождений " + std::to_wstring(differences - 3) + L".\n";
    }
    message += L"Загрузите новый снимок.";
    return {{}, message};
}

DeepSeekResult checkPhotoWithDeepSeek(const std::wstring& path,
                                     const std::shared_ptr<const PhotoCalibration>& reference) {
    if (!reference) {
        return recognizeWithDeepSeek(path);
    }

    auto local = std::async(std::launch::async, [path, reference] {
        return recognizeLocally(path, *reference);
    });
    auto deepSeek = recognizeWithDeepSeek(path);
    return comparePhotoMaps(std::move(deepSeek), local.get());
}

template <class Result, class Work>
bool startBackground(HWND window, std::future<Result>& future, Work work) {
    if (!SetTimer(window, backgroundTimer, 150, nullptr)) {
        return false;
    }
    try {
        std::packaged_task<Result()> task(std::move(work));
        auto pending = task.get_future();
        std::thread(std::move(task)).detach();
        future = std::move(pending);
        return true;
    } catch (const std::exception&) {
        KillTimer(window, backgroundTimer);
        return false;
    }
}

void requestDeepSeek(HWND window) {
    const auto path = chooseFile(window, L"Выберите снимок для отправки в DeepSeek",
                                 L"Изображения (*.png;*.jpg;*.jpeg;*.gif;*.webp)\0*.png;*.jpg;*.jpeg;*.gif;*.webp\0");
    if (path.empty()) {
        return;
    }

    if (startBackground(window, deepSeekTask, [path, reference = calibration] {
        return checkPhotoWithDeepSeek(path, reference);
    })) {
        session().status = calibration ? L"Сверяем снимок через DeepSeek и локальный анализ."
                                       : L"Ждём результат распознавания от DeepSeek.";
    } else {
        session().status = L"Не удалось запустить распознавание через DeepSeek.";
    }
    refresh(window);
}

void readDeepSeekResult(HWND window) {
    if (!deepSeekTask.valid() || deepSeekTask.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return;
    }

    KillTimer(window, backgroundTimer);
    try {
        const auto result = deepSeekTask.get();
        if (result.occupied) {
            checkObservedBoard(window, *result.occupied);
            if (calibration) {
                session().status += L"\nОбе матрицы совпали.";
                refresh(window);
            }
            return;
        }
        session().status = result.error;
    } catch (const std::exception&) {
        session().status = L"Ошибка при обработке снимка через DeepSeek.";
    }
    refresh(window);
}

void requestCamera(HWND window, CameraPurpose purpose) {
    if (startBackground(window, cameraTask, captureCameraFrame)) {
        cameraPurpose = purpose;
        session().status = L"Получаем кадр с камеры.";
    } else {
        session().status = L"Не удалось запустить съёмку.";
    }
    refresh(window);
}

void requestScaraSetup(HWND window, bool homing) {
    if (scaraSettings.port.empty()) {
        scaraStatus = L"Выберите COM-порт Arduino и сохраните настройки.";
        refresh(window);
        return;
    }
    stopRequested = false;
    if (homing || connectedPort != scaraSettings.port) {
        homedPort.clear();
    }
    if (startBackground(window, scaraTask, [port = scaraSettings.port, homing] {
        return homing ? scaraPort.home(port, stopRequested) : scaraPort.connect(port, stopRequested);
    })) {
        scaraAction = homing ? ScaraAction::home : ScaraAction::check;
        scaraStatus = homing ? L"Выполняем HOME." : L"Проверяем связь с Arduino.";
    } else {
        scaraStatus = L"Не удалось запустить подключение к SCARA.";
    }
    refresh(window);
}

void requestScaraMove(HWND window) {
    const auto plan = planScaraMove(*session().robotMove, scaraSettings);
    if (!plan.error.empty()) {
        session().status = plan.error;
        refresh(window);
        return;
    }
    stopRequested = false;
    if (startBackground(window, scaraTask, [commands = plan.commands] { return scaraPort.move(commands, stopRequested); })) {
        scaraAction = ScaraAction::gameMove;
        session().awaitingRobotCheck = true;
        session().scaraFailed = false;
        session().status = L"Передаём координаты и ждём завершения хода SCARA.";
        scaraStatus = session().status;
    } else {
        session().status = L"Не удалось запустить отправку хода.";
    }
    refresh(window);
}

void requestScaraStop(HWND window) {
    if (scaraTask.valid()) {
        stopRequested = true;
        scaraStatus = L"Останавливаем SCARA.";
        if (scaraAction == ScaraAction::gameMove) {
            session().status = scaraStatus;
        }
    } else if (!busy() && !connectedPort.empty() && startBackground(window, scaraTask, [] { return scaraPort.stop(); })) {
        scaraAction = ScaraAction::stop;
        homedPort.clear();
        stopRequested = false;
        scaraStatus = L"Передаём STOP.";
    }
    refresh(window);
}

void requestManualScaraControl(HWND window, ScaraControl action, LPARAM packedCells) {
    if (action == ScaraControl::stop) {
        requestScaraStop(window);
        return;
    }
    if (busy()) {
        return;
    }
    if (action == ScaraControl::home || action == ScaraControl::check) {
        requestScaraSetup(window, action == ScaraControl::home);
        return;
    }
    if (scaraSettings.port.empty() || connectedPort != scaraSettings.port) {
        return;
    }
    if ((action == ScaraControl::zero || action == ScaraControl::transfer) && homedPort != connectedPort) {
        return;
    }

    stopRequested = false;
    bool started = false;
    if (action == ScaraControl::transfer) {
        const int from = LOWORD(packedCells);
        const int to = HIWORD(packedCells);
        if (from >= boardSize * boardSize || to >= boardSize * boardSize || from == to) {
            return;
        }
        const Cell start{boardSize - 1 - from / boardSize, from % boardSize};
        const Cell finish{boardSize - 1 - to / boardSize, to % boardSize};
        const auto plan = planScaraMove(Move{{start, finish}, {}, Piece::empty}, scaraSettings);
        if (!plan.error.empty()) {
            scaraStatus = plan.error;
            refresh(window);
            return;
        }
        started = startBackground(window, scaraTask, [commands = plan.commands] {
            return scaraPort.move(commands, stopRequested);
        });
    } else {
        started = startBackground(window, scaraTask, [action] { return scaraPort.control(action, stopRequested); });
    }
    if (started) {
        scaraAction = ScaraAction::manualControl;
        scaraStatus = L"Ждём ответ Arduino.";
    } else {
        scaraStatus = L"Не удалось отправить команду.";
    }
    refresh(window);
}

void readScaraResult(HWND window) {
    if (scaraTask.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return;
    }
    KillTimer(window, backgroundTimer);
    ScaraResult result{false, L"Ошибка обмена с Arduino."};
    try {
        result = scaraTask.get();
    } catch (const std::exception&) {
    }
    if (closeAfterScara) {
        DestroyWindow(window);
        return;
    }
    const bool success = result.ok && !stopRequested;
    if (!success || scaraAction == ScaraAction::stop) {
        homedPort.clear();
    }
    scaraStatus = stopRequested && result.ok ? L"Команда завершилась. Проверьте положение SCARA." : result.message;
    if (scaraAction == ScaraAction::home || scaraAction == ScaraAction::check) {
        connectedPort = success ? scaraSettings.port : L"";
        if (success && scaraAction == ScaraAction::home) {
            homedPort = scaraSettings.port;
            scaraStatus = L"HOME выполнен.";
        }
    }
    if (scaraAction == ScaraAction::gameMove) {
        if (success && cameraCalibration) {
            requestCamera(window, CameraPurpose::observation);
            return;
        }
        session().scaraFailed = !success;
        session().status = success ? L"Ход выполнен. Загрузите снимок или карту для проверки."
                                   : scaraStatus + L" Проверьте фактическое положение доски.";
    }
    refresh(window);
}

void processCameraFrame(HWND window, CameraFrame frame) {
    if (!frame.photo) {
        session().status = frame.error;
    } else if (cameraPurpose == CameraPurpose::emptyBoard) {
        emptyCameraBoard = std::move(frame.photo);
        session().status = L"Пустая доска снята. Поставьте шашки в начальную позицию и снимите её.";
    } else if (cameraPurpose == CameraPurpose::startingBoard) {
        auto measured = calibratePhoto(std::move(*emptyCameraBoard), *frame.photo);
        emptyCameraBoard.reset();
        if (measured) {
            cameraCalibration = std::move(measured);
            session().status = L"Камера настроена. Сделайте ход и нажмите «Снять кадр».";
        } else {
            session().status = L"Не удалось настроить камеру. Проверьте, что доска занимает центральный квадрат кадра, и повторите настройку.";
        }
    } else {
        const auto observed = measurePhoto(*cameraCalibration, *frame.photo);
        if (observed) {
            checkObservedBoard(window, *observed, true);
            return;
        }
        session().status = L"Клетки на кадре плохо различимы. Проверьте освещение и повторите съёмку.";
    }
    refresh(window);
}

void readCameraResult(HWND window) {
    if (!cameraTask.valid() || cameraTask.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
        return;
    }
    KillTimer(window, backgroundTimer);
    try {
        processCameraFrame(window, cameraTask.get());
    } catch (const std::exception&) {
        session().status = L"Ошибка при обработке кадра с камеры.";
        refresh(window);
    }
}

constexpr auto photoFilter = L"Изображения (*.png;*.jpg;*.jpeg;*.bmp)\0*.png;*.jpg;*.jpeg;*.bmp\0";

void choosePhotoCalibration(HWND window) {
    const auto emptyPath = chooseFile(window, L"Выберите снимок пустой доски", photoFilter);
    if (emptyPath.empty()) {
        return;
    }
    const auto startPath = chooseFile(window, L"Выберите снимок начальной расстановки", photoFilter);
    if (startPath.empty()) {
        return;
    }

    auto empty = loadPhoto(emptyPath.c_str());
    const auto start = loadPhoto(startPath.c_str());
    if (empty && start) {
        auto measured = calibratePhoto(std::move(*empty), *start);
        if (measured) {
            calibration = std::make_shared<PhotoCalibration>(std::move(*measured));
            SetWindowTextW(deepSeekButton, L"Сверить DeepSeek и пиксели");
            session().status = L"Настройка завершена. Кнопка сверки запустит оба способа распознавания.";
            refresh(window);
            return;
        }
    }
    session().status = L"Не удалось настроить распознавание. Проверьте размеры, ориентацию и освещение на двух снимках.";
    refresh(window);
}

void loadBoardPicture(HWND window) {
    const auto path = chooseFile(window, L"Выберите снимок после хода", photoFilter);
    if (path.empty()) {
        return;
    }
    const auto observed = recognizeLocally(path, *calibration);
    if (observed) {
        checkObservedBoard(window, *observed);
        return;
    }
    session().status = L"Не удалось определить занятость по снимку. Проверьте видимость доски и загрузите другой снимок.";
    refresh(window);
}

void drawSquares(HDC dc, const Board& board, int left, int top, const std::vector<Cell>& highlights) {
    HBRUSH lightSquare = CreateSolidBrush(RGB(230, 226, 208));
    HBRUSH darkSquare = CreateSolidBrush(RGB(94, 125, 108));
    HBRUSH highlightSquare = CreateSolidBrush(RGB(232, 177, 71));
    HBRUSH lightPiece = CreateSolidBrush(RGB(252, 248, 234));
    HBRUSH darkPiece = CreateSolidBrush(RGB(38, 44, 43));
    HGDIOBJ oldBrush = GetCurrentObject(dc, OBJ_BRUSH);

    for (int row = 0; row < boardSize; ++row) {
        for (int col = 0; col < boardSize; ++col) {
            const int x = left + col * cellSize;
            const int y = top + row * cellSize;
            RECT square{x, y, x + cellSize, y + cellSize};
            HBRUSH color = (row + col) % 2 == 0 ? lightSquare : darkSquare;
            const bool highlight = std::find(highlights.begin(), highlights.end(), Cell{row, col}) != highlights.end();
            FillRect(dc, &square, highlight ? highlightSquare : color);

            const Piece piece = board[row][col];
            if (piece != Piece::empty) {
                const bool white = piece == Piece::whiteMan || piece == Piece::whiteKing;
                SelectObject(dc, white ? lightPiece : darkPiece);
                Ellipse(dc, x + 6, y + 6, square.right - 6, square.bottom - 6);
                if (isKing(piece)) {
                    SetTextColor(dc, white ? RGB(38, 44, 43) : RGB(252, 248, 234));
                    DrawTextW(dc, L"Д", 1, &square, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                }
            }
        }
    }

    SelectObject(dc, oldBrush);
    DeleteObject(lightSquare);
    DeleteObject(darkSquare);
    DeleteObject(highlightSquare);
    DeleteObject(lightPiece);
    DeleteObject(darkPiece);
}

bool followsPath(const Move& move, const std::vector<Cell>& path) {
    return move.path.size() > path.size() && std::equal(path.begin(), path.end(), move.path.begin());
}

void drawBoard(HDC dc) {
    const auto& view = session();
    Board board = view.game.position().board;
    std::vector<Cell> highlights;
    if (view.candidate) {
        board = afterMove(view.game.position(), *view.candidate).board;
        highlights = view.candidate->path;
        highlights.insert(highlights.end(), view.candidate->captured.begin(), view.candidate->captured.end());
    } else if (!view.manualPath.empty()) {
        const auto& path = view.manualPath;
        highlights.push_back(path.back());
        for (const auto& move : view.moves) {
            if (followsPath(move, path)) {
                highlights.push_back(move.path[path.size()]);
            }
        }
        if (path.size() > 1) {
            const Cell start = path.front();
            const Cell current = path.back();
            Piece piece = board[start.row][start.col];
            board[start.row][start.col] = Piece::empty;
            if (std::any_of(path.begin() + 1, path.end(), [](Cell cell) { return cell.row == boardSize - 1; })) {
                piece = Piece::blackKing;
            }
            board[current.row][current.col] = piece;
        }
    }
    drawSquares(dc, board, boardLeft, boardTop, highlights);

    SetTextColor(dc, RGB(38, 44, 43));
    for (int index = 0; index < boardSize; ++index) {
        const int x = boardLeft + index * cellSize;
        const int y = boardTop + index * cellSize;
        wchar_t file = static_cast<wchar_t>(L'a' + index);
        wchar_t rank = static_cast<wchar_t>(L'8' - index);
        RECT fileLabel{x, boardTop - 24, x + cellSize, boardTop};
        RECT rankLabel{boardLeft - 24, y, boardLeft, y + cellSize};
        DrawTextW(dc, &file, 1, &fileLabel, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        DrawTextW(dc, &rank, 1, &rankLabel, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }

}

std::optional<Photo> renderVirtualFrame(const Board& board) {
    constexpr int side = boardSize * cellSize;
    HDC dc = CreateCompatibleDC(nullptr);
    if (!dc) {
        return std::nullopt;
    }
    BITMAPINFO bitmapInfo{};
    bitmapInfo.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bitmapInfo.bmiHeader.biWidth = side;
    bitmapInfo.bmiHeader.biHeight = -side;
    bitmapInfo.bmiHeader.biPlanes = 1;
    bitmapInfo.bmiHeader.biBitCount = 32;
    bitmapInfo.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &bitmapInfo, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (!bitmap) {
        DeleteDC(dc);
        return std::nullopt;
    }
    HGDIOBJ previous = SelectObject(dc, bitmap);
    SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    SetBkMode(dc, TRANSPARENT);
    drawSquares(dc, board, 0, 0, {});
    GdiFlush();
    auto photo = photoFromBgra(static_cast<const unsigned char*>(pixels), side * 4, side, side);
    SelectObject(dc, previous);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return photo;
}

void readVirtualBoard(HWND window, const Board& board) {
    if (!virtualCalibration) {
        auto empty = renderVirtualFrame(Board{});
        const auto start = renderVirtualFrame(initialPosition().board);
        if (empty && start) {
            virtualCalibration = calibratePhoto(std::move(*empty), *start);
        }
    }

    const auto photo = renderVirtualFrame(board);
    if (photo && virtualCalibration) {
        const auto observed = measurePhoto(*virtualCalibration, *photo);
        if (observed) {
            checkObservedBoard(window, *observed);
            return;
        }
    }
    session().manualPath.clear();
    session().status = L"Не удалось распознать снимок виртуальной доски.";
    refresh(window);
}

void advanceTurn(HWND window) {
    beginTurn(window);
    if (manualMode && session().robotMove) {
        const auto move = *session().robotMove;
        const auto expected = afterMove(session().game.position(), move);
        readVirtualBoard(window, expected.board);
        if (!session().robotMove) {
            session().status = L"Белые сыграли " + wide(moveName(move)) + L".\n" + session().status;
            refresh(window);
        }
    }
}

void chooseManualCell(HWND window, Cell cell) {
    auto& view = session();
    if (!manualMode || busy() || gameFinished() || view.robotMove || view.candidate) {
        return;
    }

    auto& path = view.manualPath;
    if (path.size() <= 1 && std::any_of(view.moves.begin(), view.moves.end(), [cell](const Move& move) {
        return move.path.front() == cell;
    })) {
        path = {cell};
        view.status = L"Выберите одну из отмеченных клеток.";
        refresh(window);
        return;
    }
    if (path.empty()) {
        return;
    }

    const auto next = std::find_if(view.moves.begin(), view.moves.end(), [&](const Move& move) {
        return followsPath(move, path) && move.path[path.size()] == cell;
    });
    if (next == view.moves.end()) {
        return;
    }
    path.push_back(cell);
    if (path.size() == next->path.size()) {
        // During vision testing, submit the rendered image through the same board recognizer.
        readVirtualBoard(window, afterMove(view.game.position(), *next).board);
        return;
    }
    view.status = L"Продолжите взятие. Выберите следующую отмеченную клетку.";
    refresh(window);
}

HWND makeButton(HWND window, Button id, const wchar_t* label, int top, int left = panelLeft, int width = 233) {
    HWND button = CreateWindowW(L"BUTTON", label, WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                left, top, width, 35, window,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(button, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return button;
}

HWND createModeTabs(HWND window) {
    HWND tabs = CreateWindowW(WC_TABCONTROLW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                              boardLeft, 20, 380, 30, window, nullptr, nullptr, nullptr);
    if (tabs) {
        SendMessageW(tabs, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
        wchar_t manualLabel[] = L"Ручной";
        wchar_t automaticLabel[] = L"Автоматический";
        wchar_t scaraLabel[] = L"SCARA";
        TCITEMW item{};
        item.mask = TCIF_TEXT;
        item.pszText = manualLabel;
        SendMessageW(tabs, TCM_INSERTITEMW, 0, reinterpret_cast<LPARAM>(&item));
        item.pszText = automaticLabel;
        SendMessageW(tabs, TCM_INSERTITEMW, 1, reinterpret_cast<LPARAM>(&item));
        item.pszText = scaraLabel;
        SendMessageW(tabs, TCM_INSERTITEMW, 2, reinterpret_cast<LPARAM>(&item));
    }
    return tabs;
}

LRESULT CALLBACK windowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_CREATE:
            modeTabs = createModeTabs(window);
            scaraPanel = createScaraPanel(window, scaraSettings);
            if (!modeTabs || !scaraPanel) {
                return -1;
            }
            cameraButton = makeButton(window, takeCameraPicture, L"Снять кадр", 225);
            cameraSetupButton = makeButton(window, setCameraCalibration, L"Снять пустую доску", 265);
            calibrationButton = makeButton(window, setPhotoCalibration, L"Настроить по фото", 305);
            deepSeekButton = makeButton(window, loadApiPhoto, L"Отправить снимок в DeepSeek", 345);
            photoButton = makeButton(window, loadBoardPhoto, L"Распознать снимок локально", 385);
            loadButton = makeButton(window, loadMap, L"Загрузить карту", 425);
            confirmButton = makeButton(window, confirmMove, L"Подтвердить ход", 465);
            rejectButton = makeButton(window, rejectMove, L"Отклонить ход", 505);
            scaraMoveButton = makeButton(window, sendScaraMove, L"Выполнить ход", 545, panelLeft, 115);
            simulateButton = makeButton(window, simulateResult, L"Имитировать", 545, panelLeft + 122, 111);
            newGameButton = makeButton(window, newGame, L"Новая партия", 585);
            scaraStopButton = makeButton(window, stopScara, L"STOP SCARA", 20, panelLeft + 135, 98);
            advanceTurn(window);
            return 0;
        case WM_NOTIFY: {
            const auto* notice = reinterpret_cast<const NMHDR*>(lParam);
            if (notice->hwndFrom == modeTabs && notice->code == TCN_SELCHANGE && !busy()) {
                const int nextTab = TabCtrl_GetCurSel(modeTabs);
                manualMode = nextTab == 0;
                scaraMode = nextTab == 2;
                if (scaraMode || session().started) {
                    refresh(window);
                } else {
                    advanceTurn(window);
                }
            }
            return 0;
        }
        case WM_LBUTTONDOWN: {
            const int x = GET_X_LPARAM(lParam) - boardLeft;
            const int y = GET_Y_LPARAM(lParam) - boardTop;
            if (x >= 0 && y >= 0 && x < boardSize * cellSize && y < boardSize * cellSize) {
                chooseManualCell(window, {y / cellSize, x / cellSize});
            }
            return 0;
        }
        case WM_COMMAND:
            if (!manualMode && LOWORD(wParam) == stopScara) {
                requestScaraStop(window);
                return 0;
            }
            if (busy() || scaraMode) {
                return 0;
            }
            switch (LOWORD(wParam)) {
                case sendScaraMove:
                    if (!manualMode && session().robotMove && !session().awaitingRobotCheck &&
                        !homedPort.empty() && homedPort == scaraSettings.port && homedPort == connectedPort) {
                        requestScaraMove(window);
                    }
                    break;
                case takeCameraPicture:
                    if (!manualMode && cameraCalibration && !gameFinished() && !session().candidate) {
                        requestCamera(window, CameraPurpose::observation);
                    }
                    break;
                case setCameraCalibration:
                    if (!manualMode && !gameFinished() && !session().candidate) {
                        requestCamera(window, emptyCameraBoard ? CameraPurpose::startingBoard : CameraPurpose::emptyBoard);
                    }
                    break;
                case loadApiPhoto:
                    if (!manualMode && !gameFinished() && !session().candidate) {
                        requestDeepSeek(window);
                    }
                    break;
                case loadMap:
                    if (!manualMode && !gameFinished() && !session().candidate) {
                        loadBoard(window);
                    }
                    break;
                case setPhotoCalibration:
                    if (!manualMode && !gameFinished() && !session().candidate) {
                        choosePhotoCalibration(window);
                    }
                    break;
                case loadBoardPhoto:
                    if (!manualMode && !gameFinished() && !session().candidate && calibration) {
                        loadBoardPicture(window);
                    }
                    break;
                case confirmMove:
                    if (session().candidate) {
                        session().game.play(*session().candidate);
                        advanceTurn(window);
                    }
                    break;
                case rejectMove:
                    if (session().candidate) {
                        session().candidate.reset();
                        if (session().candidateFromCamera) {
                            requestCamera(window, CameraPurpose::observation);
                        } else {
                            session().status = manualMode ? L"Ход отклонён. Выберите шашку и поле ещё раз."
                                                          : L"Ход отклонён. Загрузите новый снимок или карту доски.";
                            refresh(window);
                        }
                    }
                    break;
                case simulateResult:
                    if (!manualMode && session().robotMove && !session().awaitingRobotCheck) {
                        session().game.play(*session().robotMove);
                        beginTurn(window);
                    }
                    break;
                case newGame:
                    session() = Session{};
                    advanceTurn(window);
                    break;
            }
            return 0;
        case WM_TIMER:
            if (wParam == backgroundTimer) {
                if (scaraTask.valid()) {
                    readScaraResult(window);
                } else if (cameraTask.valid()) {
                    readCameraResult(window);
                } else {
                    readDeepSeekResult(window);
                }
            }
            return 0;
        case scaraSettingsChanged:
            refresh(window);
            return 0;
        case scaraControlRequested:
            if (scaraMode && wParam <= static_cast<WPARAM>(ScaraControl::transfer)) {
                requestManualScaraControl(window, static_cast<ScaraControl>(wParam), lParam);
            }
            return 0;
        case WM_CLOSE:
            if (scaraTask.valid()) {
                closeAfterScara = true;
                requestScaraStop(window);
                return 0;
            }
            break;
        case WM_PAINT: {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(window, &paint);
            if (scaraMode) {
                EndPaint(window, &paint);
                return 0;
            }
            SetBkMode(dc, TRANSPARENT);
            HGDIOBJ oldFont = SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
            drawBoard(dc);
            RECT title{panelLeft, boardTop, panelLeft + 233, boardTop + 26};
            DrawTextW(dc, manualMode ? L"Чёрные — игрок    Белые — ПК" : L"Чёрные — игрок    Белые — SCARA",
                      -1, &title, DT_SINGLELINE);
            RECT text{panelLeft, boardTop + 34, panelLeft + 233, 221};
            std::wstring instructions;
            if (session().robotMove) {
                instructions = L"Ход SCARA " + wide(moveName(*session().robotMove)) + L".\n";
                if (!session().robotMove->captured.empty()) {
                    instructions += L"Снять шашки с клеток";
                    for (Cell cell : session().robotMove->captured) {
                        instructions += L" " + wide(cellName(cell));
                    }
                    instructions += L".\n";
                }
            }
            instructions += session().status;
            DrawTextW(dc, instructions.c_str(), -1, &text, DT_WORDBREAK);
            SelectObject(dc, oldFont);
            EndPaint(window, &paint);
            return 0;
        }
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, LPWSTR, int show) {
    INITCOMMONCONTROLSEX controls{sizeof(INITCOMMONCONTROLSEX), ICC_TAB_CLASSES};
    if (!InitCommonControlsEx(&controls)) {
        return 1;
    }
    WNDCLASSW windowClass{};
    windowClass.lpfnWndProc = windowProc;
    windowClass.hInstance = instance;
    windowClass.hCursor = LoadCursor(nullptr, IDC_ARROW);
    windowClass.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    windowClass.lpszClassName = L"ScaraCheckers";
    if (!RegisterClassW(&windowClass)) {
        return 1;
    }

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT size{0, 0, 790, 630};
    AdjustWindowRect(&size, style, FALSE);
    HWND window = CreateWindowW(windowClass.lpszClassName, L"Шашки с роботом SCARA", style,
                               CW_USEDEFAULT, CW_USEDEFAULT, size.right - size.left, size.bottom - size.top,
                               nullptr, nullptr, instance, nullptr);
    if (!window) {
        return 1;
    }
    ShowWindow(window, show);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return static_cast<int>(message.wParam);
}

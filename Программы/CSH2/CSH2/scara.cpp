#include "scara.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <locale>
#include <sstream>
#include <thread>

namespace {

std::wstring wide(const std::string& text) {
    return {text.begin(), text.end()};
}

std::string moveCommand(const ScaraPoint& from, const ScaraPoint& to) {
    std::ostringstream line;
    line.imbue(std::locale::classic());
    line << std::setprecision(8) << "MOVE_XY " << from.x << ' ' << from.y << ' ' << to.x << ' ' << to.y;
    return line.str();
}

bool startsWith(const std::string& line, const char* prefix) {
    return line.rfind(prefix, 0) == 0;
}

bool errorReply(const std::string& line) {
    return startsWith(line, "ERROR:") || startsWith(line, "HOME FAILED") || startsWith(line, "Run HOME") ||
           startsWith(line, "Send START") || startsWith(line, "CALIBRATION REQUIRED") ||
           startsWith(line, "Commands:") || startsWith(line, "Format:") || startsWith(line, "Command too long") ||
           startsWith(line, "SMARTCHESS READY");
}

template <class Send>
ScaraResult runMove(const std::vector<std::string>& commands, Send send) {
    for (std::size_t i = 0; i < commands.size(); ++i) {
        const auto result = send(commands[i]);
        if (!result.ok) {
            return {false, L"Операция " + std::to_wstring(i + 1) + L" из " + std::to_wstring(commands.size()) +
                               L". " + result.message};
        }
    }
    return {true, L"SCARA завершила ход."};
}

}  // namespace

std::filesystem::path scaraSettingsPath() {
    wchar_t program[MAX_PATH]{};
    const auto length = GetModuleFileNameW(nullptr, program, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return "scara_coordinates.txt";
    }
    return std::filesystem::path(program).parent_path() / "scara_coordinates.txt";
}

bool validScaraPort(const std::wstring& port) {
    return port.size() >= 4 && port.size() <= 12 && port.compare(0, 3, L"COM") == 0 &&
           port[3] >= L'1' && port[3] <= L'9' && std::all_of(port.begin() + 4, port.end(), [](wchar_t ch) {
               return ch >= L'0' && ch <= L'9';
           });
}

ScaraSettings loadScaraSettings(const std::filesystem::path& path) {
    ScaraSettings settings{};
    std::ifstream file(path);
    std::string line;
    while (std::getline(file, line)) {
        std::istringstream input(line);
        input.imbue(std::locale::classic());
        std::string name;
        input >> name;
        if (name == "PORT") {
            std::string value;
            if (input >> value && validScaraPort(wide(value))) {
                settings.port = wide(value);
            }
            continue;
        }

        ScaraPoint point{};
        std::string extra;
        if (!(input >> point.x >> point.y) || input >> extra || !std::isfinite(point.x) || !std::isfinite(point.y)) {
            continue;
        }
        if (name == "DROP") {
            settings.drop = point;
        } else if (name.size() == 2 && name[0] >= 'A' && name[0] <= 'H' && name[1] >= '1' && name[1] <= '8') {
            settings.cells[(name[1] - '1') * boardSize + (name[0] - 'A')] = point;
        }
    }
    return settings;
}

bool saveScaraSettings(const std::filesystem::path& path, const ScaraSettings& settings) {
    auto temporary = path;
    temporary += L".tmp." + std::to_wstring(GetCurrentProcessId());
    std::ofstream file(temporary, std::ios::trunc);
    file.imbue(std::locale::classic());
    file << std::setprecision(17);
    if (!settings.port.empty()) {
        file << "PORT " << std::string(settings.port.begin(), settings.port.end()) << '\n';
    }
    for (std::size_t i = 0; i < settings.cells.size(); ++i) {
        if (const auto& point = settings.cells[i]) {
            file << static_cast<char>('A' + i % boardSize) << static_cast<char>('1' + i / boardSize)
                 << ' ' << point->x << ' ' << point->y << '\n';
        }
    }
    if (settings.drop) {
        file << "DROP " << settings.drop->x << ' ' << settings.drop->y << '\n';
    }
    file.close();
    if (!file || !MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temporary.c_str());
        return false;
    }
    return true;
}

ScaraPlan planScaraMove(const Move& move, const ScaraSettings& settings) {
    if (move.path.size() < 2) {
        return {{}, L"У хода должны быть как минимум две клетки маршрута."};
    }
    const auto pointFor = [&](Cell cell) -> const std::optional<ScaraPoint>& {
        return settings.cells[(boardSize - 1 - cell.row) * boardSize + cell.col];
    };
    if (!move.captured.empty() && !settings.drop) {
        return {{}, L"Укажите координаты места для побитых шашек."};
    }
    for (const auto* cells : {&move.path, &move.captured}) {
        for (Cell cell : *cells) {
            if (cell.row < 0 || cell.row >= boardSize || cell.col < 0 || cell.col >= boardSize) {
                return {{}, L"В команде SCARA указана клетка за пределами доски."};
            }
            if (!pointFor(cell)) {
                return {{}, L"Задайте координаты клетки " + wide(cellName(cell)) + L" в настройках SCARA."};
            }
        }
    }

    ScaraPlan plan;
    for (std::size_t i = 1; i < move.path.size(); ++i) {
        plan.commands.push_back(moveCommand(*pointFor(move.path[i - 1]), *pointFor(move.path[i])));
    }
    for (Cell captured : move.captured) {
        plan.commands.push_back(moveCommand(*pointFor(captured), *settings.drop));
    }
    return plan;
}

ScaraPort::~ScaraPort() {
    close();
}

void ScaraPort::close() {
    if (handle != INVALID_HANDLE_VALUE) {
        CloseHandle(handle);
        handle = INVALID_HANDLE_VALUE;
    }
    openedPort.clear();
}

bool ScaraPort::write(const std::string& line) {
    DWORD written = 0;
    const auto size = static_cast<DWORD>(line.size());
    return WriteFile(handle, line.data(), size, &written, nullptr) && written == size;
}

ScaraResult ScaraPort::exchange(const std::string& command, const std::string& expected,
                                const std::atomic_bool& stop, bool motion) {
    if (handle == INVALID_HANDLE_VALUE) {
        return {false, L"Порт SCARA закрыт."};
    }
    if (stop && motion) {
        return {false, L"Отправка остановлена."};
    }
    if (!write(command + '\n')) {
        return {false, L"Не удалось записать команду в COM-порт."};
    }

    auto deadline = std::chrono::steady_clock::now() + (motion ? std::chrono::seconds(60) : std::chrono::seconds(4));
    bool stopping = false;
    std::string line;
    while (std::chrono::steady_clock::now() < deadline) {
        if (motion && stop && !stopping) {
            if (!write("S\n")) {
                return {false, L"Не удалось передать STOP в COM-порт."};
            }
            stopping = true;
            deadline = std::chrono::steady_clock::now() + std::chrono::seconds(4);
        }
        char ch = 0;
        DWORD received = 0;
        if (!ReadFile(handle, &ch, 1, &received, nullptr)) {
            return {false, L"Связь с Arduino потеряна."};
        }
        if (received == 0 || ch == '\r') {
            continue;
        }
        if (ch != '\n') {
            if (line.size() < 512) {
                line += ch;
            }
            continue;
        }
        if (startsWith(line, "STOP:")) {
            return {expected == "STOP:", wide(line)};
        }
        if (!stopping && (line == expected || (expected == "HOME OK" && startsWith(line, "HOME OK")) ||
                          (expected == "START:" && startsWith(line, "START:")))) {
            return {true, wide(line)};
        }
        if (!stopping && errorReply(line)) {
            return {false, wide(line)};
        }
        line.clear();
    }
    if (motion && !stopping) {
        write("S\n");
    }
    return {false, L"Истекло время ожидания ответа Arduino."};
}

ScaraResult ScaraPort::connect(const std::wstring& port, const std::atomic_bool& stop) {
    if (!validScaraPort(port)) {
        return {false, L"Укажите COM-порт в настройках SCARA."};
    }
    if (openedPort != port) {
        close();
        handle = CreateFileW((L"\\\\.\\" + port).c_str(), GENERIC_READ | GENERIC_WRITE,
                             0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            return {false, L"Не удалось открыть " + port + L". Проверьте подключение и закройте монитор порта."};
        }
        DCB config{};
        config.DCBlength = sizeof(config);
        if (!GetCommState(handle, &config)) {
            close();
            return {false, L"Не удалось прочитать параметры COM-порта."};
        }
        config.BaudRate = CBR_115200;
        config.ByteSize = 8;
        config.Parity = NOPARITY;
        config.StopBits = ONESTOPBIT;
        config.fBinary = TRUE;
        config.fParity = FALSE;
        config.fOutxCtsFlow = config.fOutxDsrFlow = config.fDsrSensitivity = FALSE;
        config.fOutX = config.fInX = config.fAbortOnError = config.fNull = FALSE;
        config.fDtrControl = DTR_CONTROL_DISABLE;
        config.fRtsControl = RTS_CONTROL_DISABLE;
        COMMTIMEOUTS timeouts{MAXDWORD, 0, 60, 0, 300};
        if (!SetCommState(handle, &config) || !SetCommTimeouts(handle, &timeouts)) {
            close();
            return {false, L"Не удалось настроить COM-порт на 115200 бод."};
        }
        openedPort = port;
        std::this_thread::sleep_for(std::chrono::milliseconds(1800));
        PurgeComm(handle, PURGE_RXCLEAR);
    }

    if (stop) {
        return {false, L"Подключение остановлено."};
    }
    auto hello = exchange("CONTROL_PING", "SCARA_CONTROL_READY", stop, false);
    if (!hello.ok && !stop && hello.message.rfind(L"Commands:", 0) == 0) {
        // The firmware returns this list after consuming an unrecognized line.
        hello = exchange("CONTROL_PING", "SCARA_CONTROL_READY", stop, false);
    }
    if (!hello.ok) {
        close();
        if (hello.message.rfind(L"Commands:", 0) == 0) {
            return {false, L"Arduino отвечает на " + port + L", но не распознаёт CONTROL_PING."};
        }
        return {false, L"Arduino не подтвердила прошивку SCARA на " + port + L". " + hello.message};
    }
    return {true, L"Связь с Arduino проверена на " + port + L"."};
}

ScaraResult ScaraPort::home(const std::wstring& port, const std::atomic_bool& stop) {
    const auto connected = connect(port, stop);
    if (!connected.ok || stop) {
        return connected.ok ? ScaraResult{false, L"Поиск нуля отменён."} : connected;
    }
    const auto started = control(ScaraControl::start, stop);
    if (!started.ok) {
        return started;
    }
    return exchange("HOME", "HOME OK", stop, true);
}

ScaraResult ScaraPort::control(ScaraControl action, const std::atomic_bool& stop) {
    switch (action) {
        case ScaraControl::start: return exchange("START", "START:", stop, true);
        case ScaraControl::zero: return exchange("GOTO_XY 0 0", "GOTO COMPLETE", stop, true);
        case ScaraControl::servoUp: return exchange("SERVO UP", "SERVO OK", stop, true);
        case ScaraControl::servoDown: return exchange("SERVO DOWN", "SERVO OK", stop, true);
        case ScaraControl::magnetOn: return exchange("MAGNET ON", "MAGNET OK", stop, true);
        case ScaraControl::magnetOff: return exchange("MAGNET OFF", "MAGNET OK", stop, true);
        default: return {false, L"Неизвестная команда управления SCARA."};
    }
}

ScaraResult ScaraPort::move(const std::vector<std::string>& commands, const std::atomic_bool& stop) {
    return runMove(commands, [&](const std::string& command) { return exchange(command, "MOVE COMPLETE", stop, true); });
}

ScaraResult ScaraPort::stop() {
    const std::atomic_bool ignore{false};
    return exchange("S", "STOP:", ignore, false);
}

#ifndef SCARA_H
#define SCARA_H

#include "checkers.h"

#include <atomic>
#include <filesystem>
#include <windows.h>

struct ScaraPoint {
    double x;
    double y;
};

struct ScaraSettings {
    std::wstring port;
    std::array<std::optional<ScaraPoint>, boardSize * boardSize> cells;
    std::optional<ScaraPoint> drop;
};

struct ScaraPlan {
    std::vector<std::string> commands;
    std::wstring error;
};

struct ScaraResult {
    bool ok;
    std::wstring message;
};

enum class ScaraControl { check, home, start, stop, zero, servoUp, servoDown, magnetOn, magnetOff, transfer };

std::filesystem::path scaraSettingsPath();
ScaraSettings loadScaraSettings(const std::filesystem::path& path);
bool saveScaraSettings(const std::filesystem::path& path, const ScaraSettings& settings);
bool validScaraPort(const std::wstring& port);
ScaraPlan planScaraMove(const Move& move, const ScaraSettings& settings);
constexpr UINT scaraSettingsChanged = WM_APP + 10;
constexpr UINT scaraControlRequested = WM_APP + 11;
HWND createScaraPanel(HWND owner, ScaraSettings& settings);
void updateScaraPanel(bool busy, bool connected, bool homed, bool canStop, const std::wstring& status);

class ScaraPort {
public:
    ScaraPort() = default;
    ScaraPort(const ScaraPort&) = delete;
    ScaraPort& operator=(const ScaraPort&) = delete;
    ~ScaraPort();
    ScaraResult connect(const std::wstring& port, const std::atomic_bool& stop);
    ScaraResult home(const std::wstring& port, const std::atomic_bool& stop);
    ScaraResult control(ScaraControl action, const std::atomic_bool& stop);
    ScaraResult move(const std::vector<std::string>& commands, const std::atomic_bool& stop);
    ScaraResult stop();

private:
    ScaraResult exchange(const std::string& command, const std::string& expected,
                         const std::atomic_bool& stop, bool motion);
    bool write(const std::string& line);
    void close();

    HANDLE handle = INVALID_HANDLE_VALUE;
    std::wstring openedPort;
};

#endif

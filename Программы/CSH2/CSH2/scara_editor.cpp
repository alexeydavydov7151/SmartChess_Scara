#include "scara.h"

#include <commctrl.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <iomanip>
#include <locale>
#include <sstream>

namespace {

constexpr int cellCount = boardSize * boardSize;
constexpr int savePoint = 1;
constexpr int selectPort = 2;
constexpr int firstDeviceButton = 100;

struct Editor {
    HWND owner = nullptr;
    ScaraSettings* settings = nullptr;
    HWND list = nullptr;
    HWND x = nullptr;
    HWND y = nullptr;
    HWND port = nullptr;
    HWND cellLabel = nullptr;
    HWND status = nullptr;
    HWND deviceStatus = nullptr;
    HWND saveButton = nullptr;
    HWND from = nullptr;
    HWND to = nullptr;
    std::array<HWND, 10> deviceButtons{};
};

Editor editor;

std::wstring cellLabel(int index) {
    if (index == cellCount) {
        return L"Снятые шашки";
    }
    return {static_cast<wchar_t>(L'A' + index % boardSize), static_cast<wchar_t>(L'1' + index / boardSize)};
}

std::optional<ScaraPoint>& pointAt(ScaraSettings& settings, int index) {
    return index == cellCount ? settings.drop : settings.cells[index];
}

std::wstring numberText(double value) {
    std::wostringstream text;
    text.imbue(std::locale::classic());
    text << std::setprecision(10) << value;
    return text.str();
}

std::wstring textAt(HWND control) {
    wchar_t text[64]{};
    GetWindowTextW(control, text, 64);
    return text;
}

std::wstring selectedPort() {
    auto port = textAt(editor.port);
    std::transform(port.begin(), port.end(), port.begin(), [](wchar_t ch) { return std::towupper(ch); });
    return port;
}

void refreshPorts() {
    const auto selected = textAt(editor.port);
    SendMessageW(editor.port, CB_RESETCONTENT, 0, 0);
    for (int i = 1; i <= 256; ++i) {
        const auto port = L"COM" + std::to_wstring(i);
        wchar_t target[128];
        if (QueryDosDeviceW(port.c_str(), target, 128)) {
            SendMessageW(editor.port, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(port.c_str()));
        }
    }
    SetWindowTextW(editor.port, selected.c_str());
}

std::optional<double> readNumber(std::wstring text) {
    std::replace(text.begin(), text.end(), L',', L'.');
    std::wistringstream input(text);
    input.imbue(std::locale::classic());
    double value = 0;
    if (!(input >> value) || !std::isfinite(value)) {
        return std::nullopt;
    }
    input >> std::ws;
    return input.eof() ? std::optional<double>{value} : std::nullopt;
}

void updateRow(int index) {
    const auto& point = pointAt(*editor.settings, index);
    auto x = point ? numberText(point->x) : L"—";
    auto y = point ? numberText(point->y) : L"—";
    ListView_SetItemText(editor.list, index, 1, x.data());
    ListView_SetItemText(editor.list, index, 2, y.data());
}

void selectPoint(int index) {
    const auto& point = pointAt(*editor.settings, index);
    SetWindowTextW(editor.cellLabel, cellLabel(index).c_str());
    SetWindowTextW(editor.x, point ? numberText(point->x).c_str() : L"");
    SetWindowTextW(editor.y, point ? numberText(point->y).c_str() : L"");
}

void save() {
    const int index = ListView_GetNextItem(editor.list, -1, LVNI_SELECTED);
    if (index < 0) {
        return;
    }
    const auto xText = textAt(editor.x);
    const auto yText = textAt(editor.y);
    const auto x = readNumber(xText);
    const auto y = readNumber(yText);
    if ((!x || !y) && (!xText.empty() || !yText.empty())) {
        SetWindowTextW(editor.status, L"Введите два числа в миллиметрах.");
        return;
    }
    const auto port = selectedPort();
    if (!port.empty() && !validScaraPort(port)) {
        SetWindowTextW(editor.status, L"Введите имя COM-порта Arduino.");
        return;
    }

    auto settings = *editor.settings;
    settings.port = port;
    auto& point = pointAt(settings, index);
    if (x && y) {
        point = ScaraPoint{*x, *y};
    } else {
        point.reset();
    }
    if (!saveScaraSettings(scaraSettingsPath(), settings)) {
        SetWindowTextW(editor.status, L"Не удалось сохранить файл координат.");
        return;
    }
    *editor.settings = settings;
    updateRow(index);
    SetWindowTextW(editor.status, L"Настройки сохранены.");
    PostMessageW(editor.owner, scaraSettingsChanged, 0, 0);
}

HWND control(HWND window, const wchar_t* type, const wchar_t* label, DWORD style,
             int x, int y, int width, int height, int id = 0) {
    HWND child = CreateWindowW(type, label, WS_CHILD | WS_VISIBLE | style, x, y, width, height,
                               window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
    SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), TRUE);
    return child;
}

void deviceButton(HWND window, ScaraControl action, const wchar_t* label, int x, int y, int width) {
    const int index = static_cast<int>(action);
    editor.deviceButtons[index] = control(window, L"BUTTON", label, WS_TABSTOP | BS_PUSHBUTTON,
                                         x, y, width, 29, firstDeviceButton + index);
}

HWND cellInput(HWND window, int x) {
    HWND input = control(window, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWN, x, 434, 70, 180);
    SendMessageW(input, CB_LIMITTEXT, 2, 0);
    for (int i = 0; i < cellCount; ++i) {
        const auto label = cellLabel(i);
        SendMessageW(input, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    return input;
}

int inputCell(HWND input) {
    auto label = textAt(input);
    if (label.size() != 2) {
        return -1;
    }
    label[0] = static_cast<wchar_t>(std::towupper(label[0]));
    if (label[0] < L'A' || label[0] > L'H' || label[1] < L'1' || label[1] > L'8') {
        return -1;
    }
    return (label[1] - L'1') * boardSize + (label[0] - L'A');
}

void requestControl(ScaraControl action) {
    if (action == ScaraControl::home || action == ScaraControl::check) {
        const auto port = selectedPort();
        if (!validScaraPort(port)) {
            SetWindowTextW(editor.deviceStatus, L"Выберите COM-порт Arduino или введите его имя.");
            return;
        }
        if (editor.settings->port != port) {
            editor.settings->port = port;
            if (!saveScaraSettings(scaraSettingsPath(), *editor.settings)) {
                SetWindowTextW(editor.status, L"Не удалось сохранить COM-порт в файл настроек.");
            }
        }
    } else if (action != ScaraControl::stop && selectedPort() != editor.settings->port) {
        return;
    }
    LPARAM cells = 0;
    if (action == ScaraControl::transfer) {
        const int from = inputCell(editor.from);
        const int to = inputCell(editor.to);
        if (from < 0 || to < 0 || from == to) {
            SetWindowTextW(editor.deviceStatus, L"Укажите две разные клетки от A1 до H8.");
            return;
        }
        cells = MAKELPARAM(from, to);
    }
    SendMessageW(editor.owner, scaraControlRequested, static_cast<WPARAM>(action), cells);
}

void createEditor(HWND window) {
    control(window, L"STATIC", L"Порт Arduino", 0, 18, 19, 84, 23);
    editor.port = control(window, L"COMBOBOX", L"", WS_TABSTOP | WS_VSCROLL | CBS_DROPDOWN, 106, 15, 128, 180, selectPort);
    SendMessageW(editor.port, CB_LIMITTEXT, 12, 0);
    SetWindowTextW(editor.port, editor.settings->port.c_str());
    refreshPorts();

    editor.list = control(window, WC_LISTVIEWW, L"", LVS_REPORT | LVS_SINGLESEL | WS_BORDER | WS_TABSTOP,
                          18, 54, 347, 468);
    ListView_SetExtendedListViewStyle(editor.list, LVS_EX_FULLROWSELECT | LVS_EX_GRIDLINES);
    wchar_t columns[][16] = {L"Клетка", L"X (мм)", L"Y (мм)"};
    for (int i = 0; i < 3; ++i) {
        LVCOLUMNW column{};
        column.mask = LVCF_TEXT | LVCF_WIDTH;
        column.pszText = columns[i];
        column.cx = i == 0 ? 114 : 104;
        ListView_InsertColumn(editor.list, i, &column);
    }
    for (int i = 0; i <= cellCount; ++i) {
        auto label = cellLabel(i);
        LVITEMW item{};
        item.mask = LVIF_TEXT;
        item.iItem = i;
        item.pszText = label.data();
        ListView_InsertItem(editor.list, &item);
        updateRow(i);
    }

    editor.cellLabel = control(window, L"STATIC", L"", 0, 389, 58, 190, 25);
    control(window, L"STATIC", L"X (мм)", 0, 389, 100, 50, 23);
    control(window, L"STATIC", L"Y (мм)", 0, 389, 137, 50, 23);
    editor.x = control(window, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 446, 96, 130, 26);
    editor.y = control(window, L"EDIT", L"", WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 446, 133, 130, 26);
    SendMessageW(editor.x, EM_SETLIMITTEXT, 30, 0);
    SendMessageW(editor.y, EM_SETLIMITTEXT, 30, 0);
    editor.saveButton = control(window, L"BUTTON", L"Сохранить координаты", WS_TABSTOP | BS_PUSHBUTTON,
                                389, 174, 187, 29, savePoint);
    editor.status = control(window, L"STATIC", L"Выберите клетку, введите координаты и сохраните.",
                            0, 389, 209, 328, 33);

    deviceButton(window, ScaraControl::check, L"Проверить связь", 389, 245, 136);
    deviceButton(window, ScaraControl::home, L"HOME", 532, 245, 84);
    deviceButton(window, ScaraControl::stop, L"STOP", 623, 245, 94);
    deviceButton(window, ScaraControl::start, L"START", 389, 282, 136);
    deviceButton(window, ScaraControl::zero, L"Перейти в X=0, Y=0", 532, 282, 185);
    deviceButton(window, ScaraControl::servoDown, L"Опустить магнит", 389, 319, 161);
    deviceButton(window, ScaraControl::servoUp, L"Поднять магнит", 556, 319, 161);
    deviceButton(window, ScaraControl::magnetOn, L"Включить магнит", 389, 356, 161);
    deviceButton(window, ScaraControl::magnetOff, L"Выключить магнит", 556, 356, 161);

    control(window, L"STATIC", L"Перенос между клетками", 0, 389, 402, 210, 22);
    editor.from = cellInput(window, 389);
    editor.to = cellInput(window, 467);
    deviceButton(window, ScaraControl::transfer, L"Перенести", 545, 431, 172);
    editor.deviceStatus = control(window, L"STATIC", L"", 0, 389, 472, 328, 59);

    ListView_SetItemState(editor.list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
    selectPoint(0);
}

LRESULT CALLBACK editorProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
        case WM_CREATE:
            createEditor(window);
            return 0;
        case WM_COMMAND:
            if (LOWORD(wParam) == selectPort) {
                if (HIWORD(wParam) == CBN_DROPDOWN) {
                    refreshPorts();
                } else if (HIWORD(wParam) == CBN_SELCHANGE || HIWORD(wParam) == CBN_EDITCHANGE ||
                           HIWORD(wParam) == CBN_CLOSEUP) {
                    PostMessageW(editor.owner, scaraSettingsChanged, 0, 0);
                }
            } else if (LOWORD(wParam) == savePoint && HIWORD(wParam) == BN_CLICKED) {
                save();
            } else if (HIWORD(wParam) == BN_CLICKED && LOWORD(wParam) >= firstDeviceButton &&
                       LOWORD(wParam) < firstDeviceButton + editor.deviceButtons.size()) {
                requestControl(static_cast<ScaraControl>(LOWORD(wParam) - firstDeviceButton));
            }
            return 0;
        case WM_NOTIFY: {
            const auto* notice = reinterpret_cast<const NMHDR*>(lParam);
            if (notice->hwndFrom == editor.list && notice->code == LVN_ITEMCHANGED && editor.x && editor.y) {
                const auto* change = reinterpret_cast<const NMLISTVIEW*>(lParam);
                if ((change->uNewState & LVIS_SELECTED) && !(change->uOldState & LVIS_SELECTED)) {
                    selectPoint(change->iItem);
                }
            }
            return 0;
        }
        case WM_DESTROY:
            editor = Editor{};
            return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

}  // namespace

HWND createScaraPanel(HWND owner, ScaraSettings& settings) {
    INITCOMMONCONTROLSEX controls{sizeof(INITCOMMONCONTROLSEX), ICC_LISTVIEW_CLASSES};
    InitCommonControlsEx(&controls);
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSW type{};
    type.lpfnWndProc = editorProc;
    type.hInstance = instance;
    type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    type.hbrBackground = GetSysColorBrush(COLOR_WINDOW);
    type.lpszClassName = L"ScaraCoordinatesWindow";
    if (!RegisterClassW(&type) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return nullptr;
    }
    editor.owner = owner;
    editor.settings = &settings;
    return CreateWindowExW(WS_EX_CONTROLPARENT, type.lpszClassName, L"", WS_CHILD | WS_CLIPCHILDREN,
                           28, 68, 734, 551, owner, nullptr, instance, nullptr);
}

void updateScaraPanel(bool busy, bool connected, bool homed, bool canStop, const std::wstring& status) {
    connected = connected && selectedPort() == editor.settings->port;
    homed = homed && connected;
    for (HWND field : {editor.port, editor.list, editor.x, editor.y, editor.saveButton, editor.from, editor.to}) {
        EnableWindow(field, !busy);
    }
    const auto enable = [](ScaraControl action, bool enabled) {
        EnableWindow(editor.deviceButtons[static_cast<int>(action)], enabled);
    };
    enable(ScaraControl::check, !busy);
    enable(ScaraControl::home, !busy);
    enable(ScaraControl::start, !busy && connected);
    enable(ScaraControl::stop, canStop);
    enable(ScaraControl::zero, !busy && homed);
    enable(ScaraControl::transfer, !busy && homed);
    for (ScaraControl control : {ScaraControl::servoUp, ScaraControl::servoDown, ScaraControl::magnetOn,
                                 ScaraControl::magnetOff}) {
        enable(control, !busy && connected);
    }
    SetWindowTextW(editor.deviceStatus, status.c_str());
}

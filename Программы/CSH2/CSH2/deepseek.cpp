#include "deepseek.h"
#include "third_party/json.hpp"

#include <windows.h>
#include <wincrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <cstdlib>
#include <cwctype>
#include <fstream>
#include <memory>

namespace {

using nlohmann::json;

constexpr auto prompt = R"(Read the Russian draughts board in this photograph.
Return a JSON object with board_visible and occupancy fields. If the entire 8x8 board cannot be identified, return {"board_visible":false,"occupancy":[]}.
Otherwise set board_visible to true and return occupancy as exactly 8 arrays of 8 values. White's side is at the bottom of the photo. Read rows from top (rank 8) to bottom (rank 1), and columns left (a) to right (h).
Use 1 for a cell containing a piece of either color, 0 for an empty cell, and null for a playable cell you cannot judge. Light squares are always 0. Judge the photographed position and return only the JSON object.)";

std::string readKey() {
    constexpr auto variable = "DEEPSEEK_API_KEY";
    if (const char* key = std::getenv(variable); key && *key) {
        return key;
    }

    wchar_t programPath[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, programPath, MAX_PATH);
    if (length == 0 || length >= MAX_PATH) {
        return {};
    }

    const auto directory = std::filesystem::path(programPath).parent_path();
    std::ifstream file(directory / ".env");
    const std::string assignment = std::string(variable) + '=';
    std::string line;
    while (std::getline(file, line)) {
        if (line.compare(0, 3, "\xef\xbb\xbf") == 0) {
            line.erase(0, 3);
        }
        if (line.compare(0, assignment.size(), assignment) != 0) {
            continue;
        }
        const auto start = line.find_first_not_of(" \t\r", assignment.size());
        if (start == std::string::npos) {
            return {};
        }
        const auto end = line.find_last_not_of(" \t\r");
        return line.substr(start, end - start + 1);
    }
    return {};
}

std::string imageMimeType(const std::filesystem::path& path) {
    auto extension = path.extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(),
                   [](wchar_t letter) { return std::towlower(letter); });
    if (extension == L".jpg" || extension == L".jpeg") {
        return "image/jpeg";
    }
    if (extension == L".png") {
        return "image/png";
    }
    if (extension == L".gif") {
        return "image/gif";
    }
    if (extension == L".webp") {
        return "image/webp";
    }
    return {};
}

std::string imageDataUrl(const std::filesystem::path& path, const std::string& mimeType) {
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto length = file.tellg();
    if (length <= 0 || length > 32 * 1024 * 1024) {
        return {};
    }

    std::vector<BYTE> image(static_cast<std::size_t>(length));
    file.seekg(0);
    if (!file.read(reinterpret_cast<char*>(image.data()), static_cast<std::streamsize>(length))) {
        return {};
    }

    constexpr DWORD format = CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF;
    const auto size = static_cast<DWORD>(image.size());
    DWORD encodedSize = 0;
    if (!CryptBinaryToStringA(image.data(), size, format, nullptr, &encodedSize)) {
        return {};
    }
    std::string encoded(encodedSize, '\0');
    if (!CryptBinaryToStringA(image.data(), size, format, encoded.data(), &encodedSize)) {
        return {};
    }
    encoded.resize(encodedSize);
    return "data:" + mimeType + ";base64," + encoded;
}

std::string makeRequest(const std::string& imageUrl) {
    const json content = json::array({
        {{"type", "text"}, {"text", prompt}},
        {{"type", "image_url"}, {"image_url", {{"url", imageUrl}, {"detail", "original"}}}}
    });
    return json{
        {"model", "deepseek-flash"},
        {"thinking", {{"type", "disabled"}}},
        {"response_format", {{"type", "json_object"}}},
        {"max_tokens", 512},
        {"messages", json::array({{{"role", "user"}, {"content", content}}})}
    }.dump();
}

DeepSeekResult parseResponse(const std::string& text) {
    try {
        const auto choice = json::parse(text).at("choices").at(0);
        if (choice.at("finish_reason") != "stop") {
            return {{}, L"DeepSeek не вернул полную матрицу. Попробуйте другой снимок."};
        }

        const auto content = choice.at("message").at("content").get<std::string>();
        const auto board = json::parse(content);
        if (!board.at("board_visible").get<bool>()) {
            return {{}, L"DeepSeek не увидел всю доску. Загрузите снимок, на котором видны все клетки."};
        }

        const auto& matrix = board.at("occupancy");
        Occupancy occupied{};
        if (matrix.is_array() && matrix.size() == boardSize) {
            for (int row = 0; row < boardSize; ++row) {
                if (!matrix[row].is_array() || matrix[row].size() != boardSize) {
                    return {{}, L"Размер матрицы от DeepSeek отличается от 8×8."};
                }
                for (int col = 0; col < boardSize; ++col) {
                    const auto& value = matrix[row][col];
                    if (value.is_null()) {
                        return {{}, L"DeepSeek не смог определить занятость всех клеток. Загрузите другой снимок."};
                    }
                    if (!value.is_number_integer() || (value != 0 && value != 1) ||
                        (value == 1 && (row + col) % 2 == 0)) {
                        return {{}, L"DeepSeek вернул неверное значение клетки. Проверьте ориентацию снимка."};
                    }
                    occupied[row][col] = value == 1;
                }
            }
            return {occupied, {}};
        }
        return {{}, L"Размер матрицы от DeepSeek отличается от 8×8."};
    } catch (const json::exception&) {
        return {{}, L"Не удалось прочитать JSON с матрицей DeepSeek. Попробуйте другой снимок."};
    }
}

struct CloseHttpHandle {
    void operator()(HINTERNET handle) const { WinHttpCloseHandle(handle); }
};

using HttpHandle = std::unique_ptr<void, CloseHttpHandle>;

DeepSeekResult sendRequest(const std::string& key, std::string body) {
    const HttpHandle session(WinHttpOpen(L"ScaraCheckers", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                         WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session || !WinHttpSetTimeouts(session.get(), 10000, 10000, 30000, 60000)) {
        return {{}, L"Windows не смогла подготовить запрос к DeepSeek."};
    }

    const HttpHandle connection(WinHttpConnect(session.get(), L"api.deepseek.com", INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection) {
        return {{}, L"Не удалось подключиться к DeepSeek."};
    }
    const HttpHandle request(WinHttpOpenRequest(connection.get(), L"POST", L"/chat/completions", nullptr,
                                               WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
    DWORD options = WINHTTP_DISABLE_REDIRECTS;
    if (!request || !WinHttpSetOption(request.get(), WINHTTP_OPTION_DISABLE_FEATURE, &options, sizeof(options))) {
        return {{}, L"Windows не смогла подготовить запрос к DeepSeek."};
    }

    const std::wstring headers = L"Content-Type: application/json\r\nAuthorization: Bearer " +
                                 std::wstring(key.begin(), key.end()) + L"\r\n";
    const auto size = static_cast<DWORD>(body.size());
    if (!WinHttpSendRequest(request.get(), headers.c_str(), static_cast<DWORD>(headers.size()),
                            body.data(), size, size, 0) || !WinHttpReceiveResponse(request.get(), nullptr)) {
        return {{}, L"Не получен ответ от DeepSeek. Проверьте подключение и повторите попытку."};
    }

    DWORD status = 0;
    DWORD statusSize = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &statusSize, WINHTTP_NO_HEADER_INDEX)) {
        return {{}, L"Не удалось прочитать статус ответа DeepSeek."};
    }
    if (status == 401) {
        return {{}, L"DeepSeek отклонил ключ API. Проверьте DEEPSEEK_API_KEY."};
    }
    if (status == 402) {
        return {{}, L"DeepSeek сообщил о недостаточном балансе API."};
    }
    if (status != 200) {
        return {{}, L"DeepSeek вернул ошибку HTTP " + std::to_wstring(status) + L"."};
    }

    std::string response;
    char buffer[8192];
    DWORD bytesRead = 0;
    do {
        if (!WinHttpReadData(request.get(), buffer, sizeof(buffer), &bytesRead)) {
            return {{}, L"Не удалось дочитать ответ DeepSeek."};
        }
        response.append(buffer, bytesRead);
        if (response.size() > 1024 * 1024) {
            return {{}, L"DeepSeek вернул слишком большой ответ."};
        }
    } while (bytesRead != 0);

    return parseResponse(response);
}

}  // namespace

DeepSeekResult recognizeWithDeepSeek(const std::filesystem::path& imagePath) {
    const std::string key = readKey();
    if (key.empty() || !std::all_of(key.begin(), key.end(), [](unsigned char ch) { return ch > ' ' && ch <= '~'; })) {
        return {{}, L"Укажите DEEPSEEK_API_KEY в файле .env рядом с программой."};
    }

    const auto mimeType = imageMimeType(imagePath);
    if (mimeType.empty()) {
        return {{}, L"Выберите снимок в формате JPG, PNG, GIF или WebP."};
    }
    const auto imageUrl = imageDataUrl(imagePath, mimeType);
    if (imageUrl.empty()) {
        return {{}, L"Не удалось прочитать снимок. DeepSeek принимает снимки до 32 МиБ."};
    }
    return sendRequest(key, makeRequest(imageUrl));
}

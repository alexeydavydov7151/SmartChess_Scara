#ifndef DEEPSEEK_H
#define DEEPSEEK_H

#include "checkers.h"

#include <filesystem>

struct DeepSeekResult {
    std::optional<Occupancy> occupied;
    std::wstring error;
};

DeepSeekResult recognizeWithDeepSeek(const std::filesystem::path& imagePath);

#endif

#pragma once

#include <optional>
#include <string_view>

class Database;

namespace NameFilter {
inline constexpr int MaxCharacterNameLength = 15;
inline constexpr int MinGuildNameLength = 5;
inline constexpr int MaxGuildNameLength = 24;

std::optional<bool> CheckBlockedNames(Database& database, std::string_view name,
                                      bool ignore_word_separators = false);
}

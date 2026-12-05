#pragma once

#include <string>
#include <string_view>
#include <optional>
#include <filesystem>

std::wstring Widen(std::string_view utf8);
std::string Narrow(std::wstring_view wide);

std::string ToLower(std::string_view s);
std::string Trim(std::string_view s);
bool EqualsIgnoreCase(std::string_view a, std::string_view b);

std::optional<std::string> ReadTextFile(const std::filesystem::path& path);
bool WriteTextFile(const std::filesystem::path& path, std::string_view contents);

std::filesystem::path ExecutablePath();

// Writes to stdout when a console is attached, and always to the debugger.
void Log(std::string_view message);

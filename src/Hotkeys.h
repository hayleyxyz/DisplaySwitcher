#pragma once

#include <optional>
#include <string>
#include <string_view>

struct Hotkey
{
    unsigned modifiers = 0; // MOD_CONTROL | MOD_SHIFT | MOD_ALT | MOD_WIN
    unsigned vk = 0;

    bool operator==(const Hotkey&) const = default;
};

// Parses strings such as "ctrl+shift+f1" or "win + alt + home" (case-insensitive).
std::optional<Hotkey> ParseHotkey(std::string_view text, std::string* error = nullptr);

// Canonical display form, e.g. "Ctrl+Shift+F1".
std::string FormatHotkey(const Hotkey& hotkey);

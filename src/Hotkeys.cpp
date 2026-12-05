#include "Hotkeys.h"
#include "Util.h"

#include <windows.h>

#include <vector>

namespace
{
struct KeyName
{
    const char* name;
    unsigned vk;
};

// First entry for a VK is its canonical display name.
const KeyName kNamedKeys[] = {
    {"Space", VK_SPACE},       {"Enter", VK_RETURN},       {"Return", VK_RETURN},
    {"Tab", VK_TAB},           {"Esc", VK_ESCAPE},         {"Escape", VK_ESCAPE},
    {"Backspace", VK_BACK},    {"Insert", VK_INSERT},      {"Ins", VK_INSERT},
    {"Delete", VK_DELETE},     {"Del", VK_DELETE},         {"Home", VK_HOME},
    {"End", VK_END},           {"PageUp", VK_PRIOR},       {"PgUp", VK_PRIOR},
    {"PageDown", VK_NEXT},     {"PgDn", VK_NEXT},          {"Up", VK_UP},
    {"Down", VK_DOWN},         {"Left", VK_LEFT},          {"Right", VK_RIGHT},
    {"Pause", VK_PAUSE},       {"PrintScreen", VK_SNAPSHOT}, {"PrtSc", VK_SNAPSHOT},
    {"ScrollLock", VK_SCROLL}, {"Plus", VK_OEM_PLUS},      {"Equals", VK_OEM_PLUS},
    {"Minus", VK_OEM_MINUS},   {"Comma", VK_OEM_COMMA},    {"Period", VK_OEM_PERIOD},
    {"Semicolon", VK_OEM_1},   {"Slash", VK_OEM_2},        {"Backtick", VK_OEM_3},
    {"Grave", VK_OEM_3},       {"LBracket", VK_OEM_4},     {"Backslash", VK_OEM_5},
    {"RBracket", VK_OEM_6},    {"Quote", VK_OEM_7},        {"NumpadMultiply", VK_MULTIPLY},
    {"NumpadAdd", VK_ADD},     {"NumpadSubtract", VK_SUBTRACT}, {"NumpadDecimal", VK_DECIMAL},
    {"NumpadDivide", VK_DIVIDE},
};

std::optional<unsigned> ParseKey(const std::string& lower)
{
    if (lower.size() == 1)
    {
        char c = lower[0];
        if (c >= 'a' && c <= 'z')
            return static_cast<unsigned>('A' + (c - 'a'));
        if (c >= '0' && c <= '9')
            return static_cast<unsigned>(c);
        if (c == '-')
            return VK_OEM_MINUS;
        if (c == '=')
            return VK_OEM_PLUS;
        if (c == ',')
            return VK_OEM_COMMA;
        if (c == '.')
            return VK_OEM_PERIOD;
    }
    auto parseNumberSuffix = [&](std::string_view prefix, int min, int max) -> std::optional<int> {
        if (lower.size() <= prefix.size() || lower.compare(0, prefix.size(), prefix) != 0)
            return std::nullopt;
        int n = 0;
        for (size_t i = prefix.size(); i < lower.size(); ++i)
        {
            if (lower[i] < '0' || lower[i] > '9')
                return std::nullopt;
            n = n * 10 + (lower[i] - '0');
            if (n > max)
                return std::nullopt;
        }
        if (n < min)
            return std::nullopt;
        return n;
    };
    if (auto n = parseNumberSuffix("numpad", 0, 9))
        return static_cast<unsigned>(VK_NUMPAD0 + *n);
    if (auto n = parseNumberSuffix("f", 1, 24))
        return static_cast<unsigned>(VK_F1 + *n - 1);
    for (const auto& k : kNamedKeys)
        if (lower == ToLower(k.name))
            return k.vk;
    return std::nullopt;
}
} // namespace

std::optional<Hotkey> ParseHotkey(std::string_view text, std::string* error)
{
    auto fail = [&](std::string msg) -> std::optional<Hotkey> {
        if (error)
            *error = std::move(msg);
        return std::nullopt;
    };

    std::vector<std::string> tokens;
    size_t start = 0;
    for (;;)
    {
        size_t plus = text.find('+', start);
        tokens.push_back(ToLower(Trim(text.substr(start, plus == std::string_view::npos ? text.npos : plus - start))));
        if (plus == std::string_view::npos)
            break;
        start = plus + 1;
    }

    Hotkey hk;
    bool haveKey = false;
    for (const auto& tok : tokens)
    {
        if (tok.empty())
            return fail("empty key in '" + std::string(text) + "' (use 'plus' for the + key)");
        unsigned mod = 0;
        if (tok == "ctrl" || tok == "control")
            mod = MOD_CONTROL;
        else if (tok == "shift")
            mod = MOD_SHIFT;
        else if (tok == "alt")
            mod = MOD_ALT;
        else if (tok == "win" || tok == "windows" || tok == "super" || tok == "meta")
            mod = MOD_WIN;

        if (mod)
        {
            if (hk.modifiers & mod)
                return fail("modifier '" + tok + "' repeated in '" + std::string(text) + "'");
            hk.modifiers |= mod;
            continue;
        }
        if (haveKey)
            return fail("more than one non-modifier key in '" + std::string(text) + "'");
        auto vk = ParseKey(tok);
        if (!vk)
            return fail("unknown key '" + tok + "' in '" + std::string(text) + "'");
        hk.vk = *vk;
        haveKey = true;
    }
    if (!haveKey)
        return fail("no key specified in '" + std::string(text) + "'");
    return hk;
}

std::string FormatHotkey(const Hotkey& hk)
{
    std::string out;
    if (hk.modifiers & MOD_CONTROL)
        out += "Ctrl+";
    if (hk.modifiers & MOD_SHIFT)
        out += "Shift+";
    if (hk.modifiers & MOD_ALT)
        out += "Alt+";
    if (hk.modifiers & MOD_WIN)
        out += "Win+";

    unsigned vk = hk.vk;
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9'))
        out += static_cast<char>(vk);
    else if (vk >= VK_F1 && vk <= VK_F24)
        out += "F" + std::to_string(vk - VK_F1 + 1);
    else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9)
        out += "Numpad" + std::to_string(vk - VK_NUMPAD0);
    else
    {
        const char* name = nullptr;
        for (const auto& k : kNamedKeys)
            if (k.vk == vk)
            {
                name = k.name;
                break;
            }
        out += name ? name : "VK" + std::to_string(vk);
    }
    return out;
}

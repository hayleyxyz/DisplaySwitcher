#pragma once

#include "Hotkeys.h"

#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

// How a config alias identifies a physical monitor. All specified fields must match.
struct MonitorMatch
{
    std::optional<std::string> name; // EDID friendly name, e.g. "DELL U2720Q"
    std::optional<std::string> edid; // "MFG:PROD", e.g. "GSM:5BBF"
    std::optional<std::string> path; // exact monitor device path
    std::optional<int> instance;     // 1-based index among monitors matching the other fields
};

enum class Anchor
{
    Auto,     // right of the previously listed display
    Absolute, // explicit x/y
    LeftOf,
    RightOf,
    Above,
    Below,
};

enum class Align
{
    Start, // top (left-of/right-of) or left (above/below)
    Center,
    End,   // bottom or right
};

struct PositionSpec
{
    Anchor anchor = Anchor::Auto;
    int x = 0;
    int y = 0;
    std::string relativeTo;
    Align align = Align::Start;
};

struct ModeSpec
{
    std::optional<int> width;
    std::optional<int> height;
    std::optional<double> refresh;

    bool Any() const { return width || height || refresh; }
};

struct DisplaySpec
{
    std::string monitor;     // alias from `monitors`
    bool primary = false;
    PositionSpec position;
    ModeSpec mode;
    std::string duplicateOf; // alias of another display in the same layout (clone mode)
    int line = 0;
};

struct LayoutSpec
{
    std::string name;
    std::vector<DisplaySpec> displays;
    int line = 0;

    // Explicitly marked primary, otherwise the first non-duplicate display.
    const DisplaySpec& Primary() const;
    const DisplaySpec* Find(std::string_view monitor) const;
};

struct HotkeySpec
{
    std::string keysText;
    Hotkey hotkey;
    std::vector<std::string> cycle; // layout names
    int line = 0;
};

struct Settings
{
    bool notify = true;
    std::optional<bool> startWithWindows;
};

struct Config
{
    std::map<std::string, MonitorMatch> monitors;
    std::vector<LayoutSpec> layouts; // in file order
    std::vector<HotkeySpec> hotkeys;
    Settings settings;

    const LayoutSpec* FindLayout(std::string_view name) const;
};

class ConfigError : public std::runtime_error
{
public:
    using std::runtime_error::runtime_error;
};

// Parses and validates a config document. Throws ConfigError with a "file:line: message" text.
Config ParseConfig(std::string_view yaml, std::string_view fileName = "config.yaml");

// Quotes a string for YAML output if needed.
std::string YamlQuote(std::string_view s);

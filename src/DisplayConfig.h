#pragma once

#include "Config.h"
#include "Layout.h"

#include <windows.h>

#include <optional>
#include <string>
#include <vector>

struct Monitor
{
    LUID adapterId{};
    UINT32 targetId = 0;

    std::string name;       // EDID friendly name (may be empty)
    std::string edid;       // "MFG:PROD", e.g. "GSM:5BBF" (may be empty)
    std::string devicePath; // \\?\DISPLAY#...
    std::string connection; // HDMI, DisplayPort, ...
    int instance = 1;       // 1-based among connected monitors with the same name+edid
    int instanceCount = 1;

    bool active = false;
    // Valid only when active.
    LUID sourceAdapterId{};
    UINT32 sourceId = 0;
    std::wstring gdiName; // \\.\DISPLAYn
    Point position;
    DisplayMode mode;
    bool primary = false;
};

// All connected monitors, active ones first in desktop order. Throws std::runtime_error.
std::vector<Monitor> EnumerateMonitors();

// Finds the monitor a config alias refers to. Returns nullptr and sets `error` if missing/ambiguous.
const Monitor* FindMonitor(const std::vector<Monitor>& monitors, const MonitorMatch& match, std::string* error);

// Live topology expressed in config aliases (nullopt if an active monitor has no alias).
std::optional<Topology> CurrentTopology(const Config& config, const std::vector<Monitor>& monitors);

// Applies a layout. With validateOnly, only asks Windows whether the topology is valid.
// Returns warnings (e.g. an unsupported mode that was skipped). Throws std::runtime_error.
std::vector<std::string> ApplyLayout(const Config& config, const LayoutSpec& layout, bool validateOnly);

// Human-readable list of connected monitors, with the config alias each one matches.
std::string DescribeMonitors(const std::vector<Monitor>& monitors, const Config* config);

// YAML snippet describing the current desktop as a layout called `layoutName`.
// Monitors already matched by an alias in `config` reuse it; others get new aliases.
std::string CaptureLayoutYaml(const std::vector<Monitor>& monitors, const Config* config,
                              const std::string& layoutName);

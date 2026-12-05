#pragma once

#include "Config.h"

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

struct Size
{
    int width = 0;
    int height = 0;
};

struct Point
{
    int x = 0;
    int y = 0;
    bool operator==(const Point&) const = default;
};

// Computes desktop top-left positions for every display in the layout (duplicates share their
// source's position). Results are normalised so the primary display is at (0,0).
// `sizes` must contain the desktop size of every non-duplicate display. Throws std::runtime_error.
std::map<std::string, Point> ComputePositions(const LayoutSpec& layout, const std::map<std::string, Size>& sizes);

struct DisplayMode
{
    int width = 0;
    int height = 0;
    int refresh = 0;
    int bitsPerPixel = 32;
    bool operator==(const DisplayMode&) const = default;
};

// Picks the supported mode that best satisfies a (possibly partial) spec, preferring the current
// values for anything the spec leaves out. Returns nullopt if nothing matches.
std::optional<DisplayMode> ChooseMode(const std::vector<DisplayMode>& available, const ModeSpec& spec,
                                      const DisplayMode& current);

// Which monitors are active and how they are grouped (a group of more than one is a clone set).
struct Topology
{
    std::set<std::set<std::string>> groups;
    std::string primary;
};

Topology TopologyOf(const LayoutSpec& layout);

// Returns the index of the layout a cycle hotkey should apply next.
// `current` is the live desktop topology (nullopt if it can't be expressed with config aliases).
size_t ChooseNextInCycle(const std::vector<Topology>& cycle, const std::optional<Topology>& current,
                         std::optional<size_t> lastApplied);

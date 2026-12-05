#include "Layout.h"

#include <cmath>
#include <stdexcept>
#include <tuple>

namespace
{
int AlignOffset(Align align, int refExtent, int extent)
{
    switch (align)
    {
    case Align::Center:
        return (refExtent - extent) / 2;
    case Align::End:
        return refExtent - extent;
    default:
        return 0;
    }
}
} // namespace

std::map<std::string, Point> ComputePositions(const LayoutSpec& layout, const std::map<std::string, Size>& sizes)
{
    auto sizeOf = [&](const std::string& alias) -> Size {
        auto it = sizes.find(alias);
        if (it == sizes.end())
            throw std::runtime_error("no size known for display '" + alias + "'");
        return it->second;
    };

    std::vector<const DisplaySpec*> sources;
    for (const auto& d : layout.displays)
        if (d.duplicateOf.empty())
            sources.push_back(&d);

    std::map<std::string, Point> placed;
    size_t remaining = sources.size();
    while (remaining > 0)
    {
        size_t before = remaining;
        for (size_t i = 0; i < sources.size(); ++i)
        {
            const DisplaySpec& d = *sources[i];
            if (placed.count(d.monitor))
                continue;

            Size sz = sizeOf(d.monitor);
            const PositionSpec& pos = d.position;
            std::optional<Point> p;
            if (pos.anchor == Anchor::Absolute)
                p = Point{pos.x, pos.y};
            else if (pos.anchor == Anchor::Auto)
            {
                if (i == 0)
                    p = Point{0, 0};
                else if (auto prev = placed.find(sources[i - 1]->monitor); prev != placed.end())
                    p = Point{prev->second.x + sizeOf(prev->first).width, prev->second.y};
            }
            else if (auto ref = placed.find(pos.relativeTo); ref != placed.end())
            {
                Point rp = ref->second;
                Size rs = sizeOf(pos.relativeTo);
                switch (pos.anchor)
                {
                case Anchor::LeftOf:
                    p = Point{rp.x - sz.width, rp.y + AlignOffset(pos.align, rs.height, sz.height)};
                    break;
                case Anchor::RightOf:
                    p = Point{rp.x + rs.width, rp.y + AlignOffset(pos.align, rs.height, sz.height)};
                    break;
                case Anchor::Above:
                    p = Point{rp.x + AlignOffset(pos.align, rs.width, sz.width), rp.y - sz.height};
                    break;
                case Anchor::Below:
                    p = Point{rp.x + AlignOffset(pos.align, rs.width, sz.width), rp.y + rs.height};
                    break;
                default:
                    break;
                }
            }
            if (p)
            {
                placed[d.monitor] = *p;
                --remaining;
            }
        }
        if (remaining == before)
            throw std::runtime_error("layout '" + layout.name + "': could not resolve display positions");
    }

    Point origin = placed.at(layout.Primary().monitor);
    for (auto& [alias, p] : placed)
    {
        p.x -= origin.x;
        p.y -= origin.y;
    }
    for (const auto& d : layout.displays)
        if (!d.duplicateOf.empty())
            placed[d.monitor] = placed.at(d.duplicateOf);
    return placed;
}

std::optional<DisplayMode> ChooseMode(const std::vector<DisplayMode>& available, const ModeSpec& spec,
                                      const DisplayMode& current)
{
    auto key = [&](const DisplayMode& m) {
        double refreshDiff = spec.refresh ? std::abs(m.refresh - *spec.refresh) : 0.0;
        // Lower tuple is better.
        return std::make_tuple(refreshDiff,
                               !spec.width && m.width != current.width,
                               !spec.height && m.height != current.height,
                               m.bitsPerPixel != current.bitsPerPixel,
                               !spec.refresh && m.refresh != current.refresh,
                               -static_cast<long long>(m.width) * m.height,
                               -m.refresh);
    };

    const DisplayMode* best = nullptr;
    for (const auto& m : available)
    {
        if (spec.width && m.width != *spec.width)
            continue;
        if (spec.height && m.height != *spec.height)
            continue;
        if (spec.refresh && std::abs(m.refresh - *spec.refresh) > 1.0)
            continue;
        if (!best || key(m) < key(*best))
            best = &m;
    }
    if (!best)
        return std::nullopt;
    return *best;
}

Topology TopologyOf(const LayoutSpec& layout)
{
    Topology t;
    std::map<std::string, std::set<std::string>> groups;
    for (const auto& d : layout.displays)
        groups[d.duplicateOf.empty() ? d.monitor : d.duplicateOf].insert(d.monitor);
    for (auto& [src, members] : groups)
        t.groups.insert(std::move(members));
    t.primary = layout.Primary().monitor;
    return t;
}

size_t ChooseNextInCycle(const std::vector<Topology>& cycle, const std::optional<Topology>& current,
                         std::optional<size_t> lastApplied)
{
    const size_t n = cycle.size();
    if (n == 0)
        return 0;
    if (lastApplied && *lastApplied >= n)
        lastApplied.reset();

    std::vector<size_t> matches;
    if (current)
        for (size_t i = 0; i < n; ++i)
            if (cycle[i].groups == current->groups)
                matches.push_back(i);

    if (matches.empty())
        return lastApplied ? (*lastApplied + 1) % n : 0;

    size_t at = matches.front();
    bool chosen = false;
    for (size_t i : matches)
        if (lastApplied && i == *lastApplied)
        {
            at = i;
            chosen = true;
        }
    if (!chosen)
        for (size_t i : matches)
            if (cycle[i].primary == current->primary)
            {
                at = i;
                break;
            }
    return (at + 1) % n;
}

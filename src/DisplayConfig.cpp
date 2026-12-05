#include "DisplayConfig.h"
#include "Util.h"

#include <algorithm>
#include <cstdint>
#include <map>
#include <set>
#include <sstream>
#include <stdexcept>

namespace
{
using DeviceKey = std::pair<uint64_t, UINT32>; // (adapter LUID, target or source id)

uint64_t LuidKey(LUID l)
{
    return (static_cast<uint64_t>(static_cast<uint32_t>(l.HighPart)) << 32) | l.LowPart;
}

DeviceKey TargetKeyOf(const Monitor& m) { return {LuidKey(m.adapterId), m.targetId}; }
DeviceKey SourceKeyOf(const Monitor& m) { return {LuidKey(m.sourceAdapterId), m.sourceId}; }
DeviceKey TargetKeyOf(const DISPLAYCONFIG_PATH_INFO& p) { return {LuidKey(p.targetInfo.adapterId), p.targetInfo.id}; }
DeviceKey SourceKeyOf(const DISPLAYCONFIG_PATH_INFO& p) { return {LuidKey(p.sourceInfo.adapterId), p.sourceInfo.id}; }

std::string ErrorText(LONG code)
{
    wchar_t* buf = nullptr;
    DWORD n = FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS,
                             nullptr, static_cast<DWORD>(code), 0, reinterpret_cast<wchar_t*>(&buf), 0, nullptr);
    std::string text = n ? Trim(Narrow(std::wstring_view(buf, n))) : std::string();
    if (buf)
        LocalFree(buf);
    return text + " (" + std::to_string(code) + ")";
}

struct DisplayConfigData
{
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
};

DisplayConfigData Query(UINT32 flags)
{
    DisplayConfigData d;
    for (int attempt = 0; attempt < 5; ++attempt)
    {
        UINT32 np = 0, nm = 0;
        LONG r = GetDisplayConfigBufferSizes(flags, &np, &nm);
        if (r != ERROR_SUCCESS)
            throw std::runtime_error("GetDisplayConfigBufferSizes failed: " + ErrorText(r));
        d.paths.resize(np);
        d.modes.resize(nm);
        r = QueryDisplayConfig(flags, &np, d.paths.data(), &nm, d.modes.data(), nullptr);
        if (r == ERROR_INSUFFICIENT_BUFFER)
            continue; // display configuration changed between the two calls
        if (r != ERROR_SUCCESS)
            throw std::runtime_error("QueryDisplayConfig failed: " + ErrorText(r));
        d.paths.resize(np);
        d.modes.resize(nm);
        return d;
    }
    throw std::runtime_error("QueryDisplayConfig kept changing; try again");
}

std::string DecodeEdidManufacturer(UINT16 raw)
{
    // Stored big-endian as three 5-bit letters ('A' == 1).
    UINT16 v = static_cast<UINT16>((raw >> 8) | (raw << 8));
    char c[3] = {static_cast<char>('A' - 1 + ((v >> 10) & 0x1F)), static_cast<char>('A' - 1 + ((v >> 5) & 0x1F)),
                 static_cast<char>('A' - 1 + (v & 0x1F))};
    return std::string(c, 3);
}

std::string ConnectionName(DISPLAYCONFIG_VIDEO_OUTPUT_TECHNOLOGY t)
{
    switch (t)
    {
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HD15: return "VGA";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DVI: return "DVI";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_HDMI: return "HDMI";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_LVDS: return "LVDS";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EXTERNAL: return "DisplayPort";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_DISPLAYPORT_EMBEDDED: return "DisplayPort (embedded)";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EXTERNAL: return "UDI";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_UDI_EMBEDDED: return "UDI (embedded)";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_MIRACAST: return "Miracast";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_WIRED: return "Indirect (wired)";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INDIRECT_VIRTUAL: return "Indirect (virtual)";
    case DISPLAYCONFIG_OUTPUT_TECHNOLOGY_INTERNAL: return "Internal";
    default: return "Other";
    }
}

void FillTargetInfo(Monitor& m)
{
    DISPLAYCONFIG_TARGET_DEVICE_NAME tn{};
    tn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME;
    tn.header.size = sizeof(tn);
    tn.header.adapterId = m.adapterId;
    tn.header.id = m.targetId;
    if (DisplayConfigGetDeviceInfo(&tn.header) != ERROR_SUCCESS)
        return;
    m.name = Narrow(tn.monitorFriendlyDeviceName);
    m.devicePath = Narrow(tn.monitorDevicePath);
    m.connection = ConnectionName(tn.outputTechnology);
    if (tn.flags.edidIdsValid)
    {
        char prod[8];
        snprintf(prod, sizeof(prod), "%04X", tn.edidProductCodeId);
        m.edid = DecodeEdidManufacturer(tn.edidManufactureId) + ":" + prod;
    }
}

std::wstring SourceGdiName(LUID adapter, UINT32 sourceId)
{
    DISPLAYCONFIG_SOURCE_DEVICE_NAME sn{};
    sn.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    sn.header.size = sizeof(sn);
    sn.header.adapterId = adapter;
    sn.header.id = sourceId;
    if (DisplayConfigGetDeviceInfo(&sn.header) != ERROR_SUCCESS)
        return {};
    return sn.viewGdiDeviceName;
}

bool SameIdentity(const Monitor& a, const Monitor& b)
{
    return EqualsIgnoreCase(a.name, b.name) && EqualsIgnoreCase(a.edid, b.edid);
}

std::vector<DisplayMode> SupportedModes(const std::wstring& gdiName)
{
    std::vector<DisplayMode> modes;
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    for (DWORD i = 0; EnumDisplaySettingsExW(gdiName.c_str(), i, &dm, 0); ++i)
    {
        DisplayMode m{static_cast<int>(dm.dmPelsWidth), static_cast<int>(dm.dmPelsHeight),
                      static_cast<int>(dm.dmDisplayFrequency), static_cast<int>(dm.dmBitsPerPel)};
        if (std::find(modes.begin(), modes.end(), m) == modes.end())
            modes.push_back(m);
    }
    return modes;
}

std::string DescribeMatch(const MonitorMatch& m)
{
    std::string s;
    auto add = [&](const std::string& part) { s += (s.empty() ? "" : ", ") + part; };
    if (m.name)
        add("name \"" + *m.name + "\"");
    if (m.edid)
        add("edid " + *m.edid);
    if (m.path)
        add("path " + *m.path);
    if (m.instance)
        add("instance " + std::to_string(*m.instance));
    return s;
}

std::string ModeText(const DisplayMode& m)
{
    return std::to_string(m.width) + "x" + std::to_string(m.height) + "@" + std::to_string(m.refresh) + "Hz";
}

struct GroupMember
{
    DeviceKey target;
    std::string label;
};

void ApplyTopology(const std::vector<std::vector<GroupMember>>& groups, bool validateOnly)
{
    DisplayConfigData all = Query(QDC_ALL_PATHS);

    auto findPath = [&](const DeviceKey& target, const DeviceKey& source) -> const DISPLAYCONFIG_PATH_INFO* {
        for (const auto& p : all.paths)
            if (TargetKeyOf(p) == target && SourceKeyOf(p) == source)
                return &p;
        return nullptr;
    };

    std::set<DeviceKey> usedSources;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    for (const auto& group : groups)
    {
        // Prefer the source the first monitor is already using, to minimise churn.
        std::vector<const DISPLAYCONFIG_PATH_INFO*> candidates;
        for (const auto& p : all.paths)
            if (TargetKeyOf(p) == group.front().target)
                candidates.push_back(&p);
        std::stable_sort(candidates.begin(), candidates.end(), [](auto* a, auto* b) {
            return (a->flags & DISPLAYCONFIG_PATH_ACTIVE) > (b->flags & DISPLAYCONFIG_PATH_ACTIVE);
        });

        std::optional<DeviceKey> chosen;
        for (const auto* c : candidates)
        {
            DeviceKey src = SourceKeyOf(*c);
            if (usedSources.count(src))
                continue;
            bool ok = std::all_of(group.begin() + 1, group.end(),
                                  [&](const GroupMember& m) { return findPath(m.target, src) != nullptr; });
            if (ok)
            {
                chosen = src;
                break;
            }
        }
        if (!chosen)
        {
            if (group.size() > 1)
            {
                std::string names;
                for (const auto& m : group)
                    names += (names.empty() ? "" : ", ") + m.label;
                throw std::runtime_error("cannot duplicate " + names +
                                         " (they may be on different graphics adapters)");
            }
            throw std::runtime_error("no free display output for " + group.front().label +
                                     " (too many monitors for the graphics adapter?)");
        }
        usedSources.insert(*chosen);
        for (const auto& m : group)
            paths.push_back(*findPath(m.target, *chosen));
    }

    // Keep the existing modes of paths that are already active; let Windows pick the rest.
    std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    std::map<UINT32, UINT32> remapped;
    auto remap = [&](UINT32& idx) {
        if (idx == DISPLAYCONFIG_PATH_MODE_IDX_INVALID)
            return;
        if (idx >= all.modes.size())
        {
            idx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
            return;
        }
        auto [it, inserted] = remapped.try_emplace(idx, static_cast<UINT32>(modes.size()));
        if (inserted)
            modes.push_back(all.modes[idx]);
        idx = it->second;
    };
    std::vector<DISPLAYCONFIG_PATH_INFO> bare = paths;
    for (size_t i = 0; i < paths.size(); ++i)
    {
        bool wasActive = (paths[i].flags & DISPLAYCONFIG_PATH_ACTIVE) != 0;
        paths[i].flags = DISPLAYCONFIG_PATH_ACTIVE;
        bare[i].flags = DISPLAYCONFIG_PATH_ACTIVE;
        bare[i].sourceInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        bare[i].targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        if (wasActive)
        {
            remap(paths[i].sourceInfo.modeInfoIdx);
            remap(paths[i].targetInfo.modeInfoIdx);
        }
        else
        {
            paths[i].sourceInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
            paths[i].targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
        }
    }

    const UINT32 action = validateOnly ? SDC_VALIDATE : SDC_APPLY;
    const UINT32 save = validateOnly ? 0 : SDC_SAVE_TO_DATABASE;
    const UINT32 n = static_cast<UINT32>(paths.size());

    LONG r = SetDisplayConfig(n, paths.data(), static_cast<UINT32>(modes.size()), modes.empty() ? nullptr : modes.data(),
                              action | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES | save);
    if (r == ERROR_SUCCESS)
        return;
    LONG first = r;
    r = SetDisplayConfig(n, bare.data(), 0, nullptr, action | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_ALLOW_CHANGES | save);
    if (r == ERROR_SUCCESS)
        return;
    r = SetDisplayConfig(n, bare.data(), 0, nullptr, action | SDC_TOPOLOGY_SUPPLIED | SDC_ALLOW_PATH_ORDER_CHANGES);
    if (r == ERROR_SUCCESS)
        return;
    throw std::runtime_error("Windows rejected the monitor arrangement: " + ErrorText(first));
}

std::string Slug(const std::string& s)
{
    std::string out;
    for (char c : ToLower(s))
    {
        bool alnum = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
        if (alnum)
            out += c;
        else if (!out.empty() && out.back() != '-')
            out += '-';
    }
    while (!out.empty() && out.back() == '-')
        out.pop_back();
    return out.empty() ? "monitor" : out;
}
} // namespace

std::vector<Monitor> EnumerateMonitors()
{
    std::vector<Monitor> monitors;
    std::map<DeviceKey, size_t> index;

    auto ensure = [&](const DISPLAYCONFIG_PATH_INFO& p) -> Monitor& {
        DeviceKey k = TargetKeyOf(p);
        auto it = index.find(k);
        if (it != index.end())
            return monitors[it->second];
        Monitor m;
        m.adapterId = p.targetInfo.adapterId;
        m.targetId = p.targetInfo.id;
        FillTargetInfo(m);
        index[k] = monitors.size();
        monitors.push_back(std::move(m));
        return monitors.back();
    };

    for (const auto& p : Query(QDC_ALL_PATHS).paths)
        if (p.targetInfo.targetAvailable)
            ensure(p);

    for (const auto& p : Query(QDC_ONLY_ACTIVE_PATHS).paths)
    {
        Monitor& m = ensure(p);
        m.active = true;
        m.sourceAdapterId = p.sourceInfo.adapterId;
        m.sourceId = p.sourceInfo.id;
        m.gdiName = SourceGdiName(p.sourceInfo.adapterId, p.sourceInfo.id);
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (!m.gdiName.empty() && EnumDisplaySettingsExW(m.gdiName.c_str(), ENUM_CURRENT_SETTINGS, &dm, 0))
        {
            m.position = {dm.dmPosition.x, dm.dmPosition.y};
            m.mode = {static_cast<int>(dm.dmPelsWidth), static_cast<int>(dm.dmPelsHeight),
                      static_cast<int>(dm.dmDisplayFrequency), static_cast<int>(dm.dmBitsPerPel)};
            m.primary = m.position == Point{0, 0};
        }
    }

    // Instance numbers among identical monitors, ordered by device path (stable per port).
    for (auto& m : monitors)
    {
        m.instance = 1;
        m.instanceCount = 0;
        for (const auto& other : monitors)
            if (SameIdentity(m, other))
            {
                ++m.instanceCount;
                if (ToLower(other.devicePath) < ToLower(m.devicePath))
                    ++m.instance;
            }
    }

    std::stable_sort(monitors.begin(), monitors.end(), [](const Monitor& a, const Monitor& b) {
        if (a.active != b.active)
            return a.active;
        if (a.active)
            return std::tie(a.position.x, a.position.y) < std::tie(b.position.x, b.position.y);
        return ToLower(a.name) < ToLower(b.name);
    });
    return monitors;
}

const Monitor* FindMonitor(const std::vector<Monitor>& monitors, const MonitorMatch& match, std::string* error)
{
    std::vector<const Monitor*> hits;
    for (const auto& m : monitors)
    {
        if (match.path && !EqualsIgnoreCase(m.devicePath, *match.path))
            continue;
        if (match.name && !EqualsIgnoreCase(m.name, *match.name))
            continue;
        if (match.edid && !EqualsIgnoreCase(m.edid, *match.edid))
            continue;
        hits.push_back(&m);
    }
    std::sort(hits.begin(), hits.end(),
              [](const Monitor* a, const Monitor* b) { return ToLower(a->devicePath) < ToLower(b->devicePath); });

    auto fail = [&](const std::string& msg) -> const Monitor* {
        if (error)
            *error = msg;
        return nullptr;
    };
    if (hits.empty())
        return fail("(" + DescribeMatch(match) + ") is not connected");
    if (match.instance)
    {
        if (static_cast<size_t>(*match.instance) > hits.size())
            return fail("(" + DescribeMatch(match) + ") only " + std::to_string(hits.size()) + " matching monitor(s) connected");
        return hits[static_cast<size_t>(*match.instance) - 1];
    }
    if (hits.size() > 1)
        return fail("(" + DescribeMatch(match) + ") matches " + std::to_string(hits.size()) +
                    " monitors; add 'instance: 1'..'" + std::to_string(hits.size()) + "' or a 'path'");
    return hits.front();
}

std::optional<Topology> CurrentTopology(const Config& config, const std::vector<Monitor>& monitors)
{
    std::map<DeviceKey, std::string> aliasOf;
    for (const auto& [alias, match] : config.monitors)
        if (const Monitor* m = FindMonitor(monitors, match, nullptr))
            aliasOf.try_emplace(TargetKeyOf(*m), alias);

    Topology t;
    std::map<DeviceKey, std::set<std::string>> groups;
    for (const auto& m : monitors)
    {
        if (!m.active)
            continue;
        auto it = aliasOf.find(TargetKeyOf(m));
        if (it == aliasOf.end())
            return std::nullopt;
        groups[SourceKeyOf(m)].insert(it->second);
        if (m.primary)
            t.primary = it->second;
    }
    for (auto& [src, members] : groups)
        t.groups.insert(std::move(members));
    return t;
}

std::vector<std::string> ApplyLayout(const Config& config, const LayoutSpec& layout, bool validateOnly)
{
    std::vector<std::string> warnings;
    std::vector<Monitor> monitors = EnumerateMonitors();

    std::map<std::string, DeviceKey> targetOf;
    for (const auto& d : layout.displays)
    {
        std::string err;
        const Monitor* m = FindMonitor(monitors, config.monitors.at(d.monitor), &err);
        if (!m)
            throw std::runtime_error("monitor '" + d.monitor + "' " + err);
        targetOf[d.monitor] = TargetKeyOf(*m);
    }

    std::vector<std::vector<GroupMember>> groups;
    std::set<std::set<DeviceKey>> desired;
    for (const auto& d : layout.displays)
    {
        if (!d.duplicateOf.empty())
            continue;
        std::vector<GroupMember> group{{targetOf[d.monitor], d.monitor}};
        for (const auto& dup : layout.displays)
            if (dup.duplicateOf == d.monitor)
                group.push_back({targetOf[dup.monitor], dup.monitor});
        std::set<DeviceKey> keys;
        for (const auto& g : group)
            keys.insert(g.target);
        desired.insert(keys);
        groups.push_back(std::move(group));
    }

    std::map<DeviceKey, std::set<DeviceKey>> currentBySource;
    for (const auto& m : monitors)
        if (m.active)
            currentBySource[SourceKeyOf(m)].insert(TargetKeyOf(m));
    std::set<std::set<DeviceKey>> current;
    for (auto& [src, keys] : currentBySource)
        current.insert(keys);

    const bool topologyChanges = desired != current;
    if (topologyChanges || validateOnly)
        ApplyTopology(groups, validateOnly);
    if (validateOnly)
        return warnings;
    if (topologyChanges)
        monitors = EnumerateMonitors();

    std::map<DeviceKey, const Monitor*> byTarget;
    for (const auto& m : monitors)
        byTarget[TargetKeyOf(m)] = &m;

    struct Planned
    {
        const DisplaySpec* spec;
        const Monitor* monitor;
        DisplayMode mode;
    };
    std::vector<Planned> planned;
    std::map<std::string, Size> sizes;
    for (const auto& d : layout.displays)
    {
        if (!d.duplicateOf.empty())
            continue;
        auto it = byTarget.find(targetOf[d.monitor]);
        if (it == byTarget.end() || !it->second->active || it->second->gdiName.empty())
            throw std::runtime_error("monitor '" + d.monitor + "' did not turn on");
        const Monitor* m = it->second;
        DisplayMode mode = m->mode;
        if (d.mode.Any())
        {
            if (auto chosen = ChooseMode(SupportedModes(m->gdiName), d.mode, m->mode))
                mode = *chosen;
            else
            {
                std::string want = (d.mode.width ? std::to_string(*d.mode.width) : "*") + "x" +
                                   (d.mode.height ? std::to_string(*d.mode.height) : "*") + "@" +
                                   (d.mode.refresh ? std::to_string(static_cast<int>(*d.mode.refresh + 0.5)) : "*") + "Hz";
                warnings.push_back("'" + d.monitor + "' does not support " + want + "; keeping " + ModeText(m->mode));
            }
        }
        sizes[d.monitor] = {mode.width, mode.height};
        planned.push_back({&d, m, mode});
    }

    auto positions = ComputePositions(layout, sizes);
    const std::string& primary = layout.Primary().monitor;

    bool changed = false;
    for (const auto& p : planned)
        if (!(p.monitor->mode == p.mode) || !(p.monitor->position == positions[p.spec->monitor]) ||
            p.monitor->primary != (p.spec->monitor == primary))
            changed = true;
    if (!changed)
        return warnings;

    for (const auto& p : planned)
    {
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        dm.dmFields = DM_POSITION;
        dm.dmPosition = {positions[p.spec->monitor].x, positions[p.spec->monitor].y};
        if (!(p.monitor->mode == p.mode))
        {
            dm.dmFields |= DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_BITSPERPEL;
            dm.dmPelsWidth = static_cast<DWORD>(p.mode.width);
            dm.dmPelsHeight = static_cast<DWORD>(p.mode.height);
            dm.dmDisplayFrequency = static_cast<DWORD>(p.mode.refresh);
            dm.dmBitsPerPel = static_cast<DWORD>(p.mode.bitsPerPixel);
        }
        DWORD flags = CDS_UPDATEREGISTRY | CDS_NORESET;
        if (p.spec->monitor == primary)
            flags |= CDS_SET_PRIMARY;
        LONG r = ChangeDisplaySettingsExW(p.monitor->gdiName.c_str(), &dm, nullptr, flags, nullptr);
        if (r != DISP_CHANGE_SUCCESSFUL)
            throw std::runtime_error("could not set position/mode of '" + p.spec->monitor + "' (code " + std::to_string(r) + ")");
    }
    LONG r = ChangeDisplaySettingsExW(nullptr, nullptr, nullptr, 0, nullptr);
    if (r != DISP_CHANGE_SUCCESSFUL)
        throw std::runtime_error("could not apply display settings (code " + std::to_string(r) + ")");
    return warnings;
}

std::string DescribeMonitors(const std::vector<Monitor>& monitors, const Config* config)
{
    std::ostringstream out;
    out << "Connected monitors (" << monitors.size() << "):\n";
    int n = 0;
    for (const auto& m : monitors)
    {
        out << "\n  [" << ++n << "] " << (m.name.empty() ? "(no name)" : m.name) << "\n";
        out << "      edid:       " << (m.edid.empty() ? "(unknown)" : m.edid) << "\n";
        if (m.instanceCount > 1)
            out << "      instance:   " << m.instance << " of " << m.instanceCount << "\n";
        out << "      connection: " << m.connection << "\n";
        out << "      path:       " << m.devicePath << "\n";
        if (m.active)
            out << "      state:      active, " << ModeText(m.mode) << " at (" << m.position.x << ", " << m.position.y
                << ")" << (m.primary ? ", primary" : "") << ", " << Narrow(m.gdiName) << "\n";
        else
            out << "      state:      inactive\n";
        if (config)
        {
            std::string aliases;
            for (const auto& [alias, match] : config->monitors)
                if (FindMonitor(monitors, match, nullptr) == &m)
                    aliases += (aliases.empty() ? "" : ", ") + alias;
            out << "      alias:      " << (aliases.empty() ? "(none in config)" : aliases) << "\n";
        }
    }
    return out.str();
}

std::string CaptureLayoutYaml(const std::vector<Monitor>& monitors, const Config* config, const std::string& layoutName)
{
    std::map<const Monitor*, std::string> aliasOf;
    std::set<std::string> taken;
    if (config)
    {
        for (const auto& [alias, match] : config->monitors)
        {
            taken.insert(alias);
            if (const Monitor* m = FindMonitor(monitors, match, nullptr))
                aliasOf.try_emplace(m, alias);
        }
    }

    std::ostringstream mon;
    for (const auto& m : monitors)
    {
        if (aliasOf.count(&m))
            continue;
        std::string base = Slug(m.name);
        std::string alias = base;
        for (int i = 2; taken.count(alias); ++i)
            alias = base + "-" + std::to_string(i);
        taken.insert(alias);
        aliasOf[&m] = alias;

        std::string fields;
        auto add = [&](const std::string& f) { fields += (fields.empty() ? "" : ", ") + f; };
        if (!m.name.empty())
            add("name: " + YamlQuote(m.name));
        if (!m.edid.empty())
            add("edid: " + YamlQuote(m.edid));
        if (m.name.empty() && m.edid.empty())
            add("path: " + YamlQuote(m.devicePath));
        else if (m.instanceCount > 1)
            add("instance: " + std::to_string(m.instance));
        mon << "  " << alias << ": { " << fields << " }" << (m.active ? "" : "   # currently inactive") << "\n";
    }

    // Primary first, then left-to-right; clones follow their source.
    std::vector<const Monitor*> active;
    for (const auto& m : monitors)
        if (m.active)
            active.push_back(&m);
    std::stable_sort(active.begin(), active.end(), [](const Monitor* a, const Monitor* b) {
        if (a->primary != b->primary)
            return a->primary;
        return std::tie(a->position.x, a->position.y) < std::tie(b->position.x, b->position.y);
    });

    std::ostringstream lay;
    std::map<DeviceKey, const Monitor*> sourceOwner;
    for (const Monitor* m : active)
    {
        const std::string& alias = aliasOf[m];
        auto [it, first] = sourceOwner.try_emplace(SourceKeyOf(*m), m);
        if (!first)
        {
            lay << "      - { monitor: " << alias << ", duplicate-of: " << aliasOf[it->second] << " }\n";
            continue;
        }
        lay << "      - { monitor: " << alias << (m->primary ? ", primary: true" : "") << ", position: { x: "
            << m->position.x << ", y: " << m->position.y << " }, mode: { width: " << m->mode.width
            << ", height: " << m->mode.height << ", refresh: " << m->mode.refresh << " } }\n";
    }

    std::ostringstream out;
    std::string monText = mon.str();
    if (!monText.empty())
        out << "monitors:\n" << monText << "\n";
    out << "layouts:\n  " << YamlQuote(layoutName) << ":\n    displays:\n" << lay.str();
    return out.str();
}

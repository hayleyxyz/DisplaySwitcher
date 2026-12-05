#include "Config.h"
#include "Util.h"

#include <ryml_all.hpp>

#include <charconv>
#include <set>

namespace
{
struct YamlError
{
    std::string message;
    size_t line; // 1-based, 0 = unknown
};

[[noreturn]] void ThrowFromLocation(ryml::csubstr msg, const ryml::Location& loc)
{
    throw YamlError{std::string(msg.str, msg.len), loc.line == ryml::npos ? 0 : loc.line};
}

[[noreturn]] void OnBasicError(ryml::csubstr msg, const ryml::ErrorDataBasic& data, void*)
{
    ThrowFromLocation(msg, data.location);
}

[[noreturn]] void OnParseError(ryml::csubstr msg, const ryml::ErrorDataParse& data, void*)
{
    ThrowFromLocation(msg, data.ymlloc);
}

[[noreturn]] void OnVisitError(ryml::csubstr msg, const ryml::ErrorDataVisit&, void*)
{
    throw YamlError{std::string(msg.str, msg.len), 0};
}

void InstallRymlCallbacks()
{
    static bool installed = [] {
        ryml::Callbacks cb;
        cb.set_error_basic(&OnBasicError).set_error_parse(&OnParseError).set_error_visit(&OnVisitError);
        ryml::set_callbacks(cb);
        return true;
    }();
    (void)installed;
}

std::string Str(ryml::csubstr s)
{
    return s.str ? std::string(s.str, s.len) : std::string();
}

class Reader
{
public:
    Reader(ryml::Parser& parser, std::string file) : m_parser(parser), m_file(std::move(file)) {}

    int Line(ryml::ConstNodeRef n) const
    {
        ryml::Location loc = n.location(m_parser);
        return loc.line == ryml::npos ? 0 : static_cast<int>(loc.line) + 1;
    }

    [[noreturn]] void Fail(int line, const std::string& msg) const
    {
        if (line > 0)
            throw ConfigError(m_file + ":" + std::to_string(line) + ": " + msg);
        throw ConfigError(m_file + ": " + msg);
    }

    [[noreturn]] void Fail(ryml::ConstNodeRef n, const std::string& msg) const { Fail(Line(n), msg); }

    std::string Key(ryml::ConstNodeRef n) const { return Str(n.key()); }

    void RequireMap(ryml::ConstNodeRef n, const std::string& what) const
    {
        if (!n.is_map())
            Fail(n, what + " must be a mapping (key: value)");
    }

    void RequireSeq(ryml::ConstNodeRef n, const std::string& what) const
    {
        if (!n.is_seq())
            Fail(n, what + " must be a list");
    }

    std::string String(ryml::ConstNodeRef n, const std::string& what) const
    {
        if (!n.has_val() || n.val_is_null())
            Fail(n, what + " must be a non-empty string");
        std::string s = Str(n.val());
        if (s.empty())
            Fail(n, what + " must be a non-empty string");
        return s;
    }

    bool Bool(ryml::ConstNodeRef n, const std::string& what) const
    {
        std::string s = n.has_val() ? ToLower(Str(n.val())) : std::string();
        if (s == "true" || s == "yes" || s == "on")
            return true;
        if (s == "false" || s == "no" || s == "off")
            return false;
        Fail(n, what + " must be true or false");
    }

    int Int(ryml::ConstNodeRef n, const std::string& what) const
    {
        std::string s = n.has_val() ? Str(n.val()) : std::string();
        int v = 0;
        auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
        if (s.empty() || ec != std::errc() || p != s.data() + s.size())
            Fail(n, what + " must be an integer");
        return v;
    }

    double Number(ryml::ConstNodeRef n, const std::string& what) const
    {
        std::string s = n.has_val() ? Str(n.val()) : std::string();
        double v = 0;
        auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
        if (s.empty() || ec != std::errc() || p != s.data() + s.size())
            Fail(n, what + " must be a number");
        return v;
    }

    [[noreturn]] void UnknownKey(ryml::ConstNodeRef n, const std::string& where, const char* allowed) const
    {
        Fail(n, "unknown key '" + Key(n) + "' in " + where + " (allowed: " + allowed + ")");
    }

private:
    ryml::Parser& m_parser;
    std::string m_file;
};

MonitorMatch ReadMonitor(const Reader& r, ryml::ConstNodeRef n, const std::string& alias)
{
    MonitorMatch m;
    if (!n.is_map())
    {
        // Shorthand: `alias: "Friendly Name"`
        m.name = r.String(n, "monitor '" + alias + "'");
        return m;
    }
    for (ryml::ConstNodeRef c : n.children())
    {
        std::string k = r.Key(c);
        if (k == "name")
            m.name = r.String(c, "name");
        else if (k == "edid")
            m.edid = r.String(c, "edid");
        else if (k == "path")
            m.path = r.String(c, "path");
        else if (k == "instance")
        {
            m.instance = r.Int(c, "instance");
            if (*m.instance < 1)
                r.Fail(c, "instance is 1-based and must be >= 1");
        }
        else
            r.UnknownKey(c, "monitor '" + alias + "'", "name, edid, path, instance");
    }
    if (!m.name && !m.edid && !m.path)
        r.Fail(n, "monitor '" + alias + "' needs at least one of name, edid or path");
    return m;
}

PositionSpec ReadPosition(const Reader& r, ryml::ConstNodeRef n)
{
    r.RequireMap(n, "position");
    PositionSpec p;
    bool hasX = false, hasY = false, hasAlign = false;
    for (ryml::ConstNodeRef c : n.children())
    {
        std::string k = r.Key(c);
        Anchor a = Anchor::Auto;
        if (k == "x")
        {
            p.x = r.Int(c, "x");
            hasX = true;
        }
        else if (k == "y")
        {
            p.y = r.Int(c, "y");
            hasY = true;
        }
        else if (k == "left-of")
            a = Anchor::LeftOf;
        else if (k == "right-of")
            a = Anchor::RightOf;
        else if (k == "above")
            a = Anchor::Above;
        else if (k == "below")
            a = Anchor::Below;
        else if (k == "align")
        {
            std::string v = ToLower(r.String(c, "align"));
            hasAlign = true;
            if (v == "top" || v == "left" || v == "start")
                p.align = Align::Start;
            else if (v == "center" || v == "centre" || v == "middle")
                p.align = Align::Center;
            else if (v == "bottom" || v == "right" || v == "end")
                p.align = Align::End;
            else
                r.Fail(c, "align must be top, center, bottom, left or right");
        }
        else
            r.UnknownKey(c, "position", "x, y, left-of, right-of, above, below, align");

        if (a != Anchor::Auto)
        {
            if (p.anchor != Anchor::Auto)
                r.Fail(c, "position can only have one of left-of, right-of, above, below");
            p.anchor = a;
            p.relativeTo = r.String(c, k);
        }
    }
    if (hasX || hasY)
    {
        if (p.anchor != Anchor::Auto)
            r.Fail(n, "position cannot mix x/y with left-of/right-of/above/below");
        if (!hasX || !hasY)
            r.Fail(n, "position needs both x and y");
        if (hasAlign)
            r.Fail(n, "align only applies to relative positions");
        p.anchor = Anchor::Absolute;
    }
    else if (p.anchor == Anchor::Auto)
        r.Fail(n, "position needs x/y or one of left-of, right-of, above, below");
    return p;
}

ModeSpec ReadMode(const Reader& r, ryml::ConstNodeRef n)
{
    r.RequireMap(n, "mode");
    ModeSpec m;
    for (ryml::ConstNodeRef c : n.children())
    {
        std::string k = r.Key(c);
        if (k == "width")
            m.width = r.Int(c, "width");
        else if (k == "height")
            m.height = r.Int(c, "height");
        else if (k == "refresh")
            m.refresh = r.Number(c, "refresh");
        else
            r.UnknownKey(c, "mode", "width, height, refresh");
    }
    if ((m.width && *m.width <= 0) || (m.height && *m.height <= 0) || (m.refresh && *m.refresh <= 0))
        r.Fail(n, "mode values must be positive");
    return m;
}

DisplaySpec ReadDisplay(const Reader& r, ryml::ConstNodeRef n)
{
    DisplaySpec d;
    d.line = r.Line(n);
    if (!n.is_map())
    {
        // Shorthand: `- mon2`
        d.monitor = r.String(n, "display");
        return d;
    }
    for (ryml::ConstNodeRef c : n.children())
    {
        std::string k = r.Key(c);
        if (k == "monitor")
            d.monitor = r.String(c, "monitor");
        else if (k == "primary")
            d.primary = r.Bool(c, "primary");
        else if (k == "position")
            d.position = ReadPosition(r, c);
        else if (k == "mode")
            d.mode = ReadMode(r, c);
        else if (k == "duplicate-of")
            d.duplicateOf = r.String(c, "duplicate-of");
        else
            r.UnknownKey(c, "display", "monitor, primary, position, mode, duplicate-of");
    }
    if (d.monitor.empty())
        r.Fail(n, "display is missing 'monitor'");
    return d;
}

LayoutSpec ReadLayout(const Reader& r, ryml::ConstNodeRef n, std::string name)
{
    LayoutSpec l;
    l.name = std::move(name);
    l.line = r.Line(n);
    ryml::ConstNodeRef displays;
    if (n.is_seq())
        displays = n; // Shorthand: `layout: [mon1, mon2]`
    else
    {
        r.RequireMap(n, "layout '" + l.name + "'");
        for (ryml::ConstNodeRef c : n.children())
        {
            if (r.Key(c) == "displays")
                displays = c;
            else
                r.UnknownKey(c, "layout '" + l.name + "'", "displays");
        }
        if (displays.invalid())
            r.Fail(n, "layout '" + l.name + "' is missing 'displays'");
    }
    r.RequireSeq(displays, "displays");
    for (ryml::ConstNodeRef c : displays.children())
        l.displays.push_back(ReadDisplay(r, c));
    if (l.displays.empty())
        r.Fail(displays, "layout '" + l.name + "' has no displays");
    return l;
}

HotkeySpec ReadHotkey(const Reader& r, ryml::ConstNodeRef n)
{
    r.RequireMap(n, "hotkey");
    HotkeySpec h;
    h.line = r.Line(n);
    bool haveCycle = false;
    for (ryml::ConstNodeRef c : n.children())
    {
        std::string k = r.Key(c);
        if (k == "keys")
        {
            h.keysText = r.String(c, "keys");
            std::string err;
            auto hk = ParseHotkey(h.keysText, &err);
            if (!hk)
                r.Fail(c, err);
            h.hotkey = *hk;
        }
        else if (k == "cycle")
        {
            haveCycle = true;
            if (c.is_seq())
            {
                for (ryml::ConstNodeRef item : c.children())
                    h.cycle.push_back(r.String(item, "layout name"));
            }
            else
                h.cycle.push_back(r.String(c, "cycle"));
        }
        else
            r.UnknownKey(c, "hotkey", "keys, cycle");
    }
    if (h.keysText.empty())
        r.Fail(n, "hotkey is missing 'keys'");
    if (!haveCycle || h.cycle.empty())
        r.Fail(n, "hotkey '" + h.keysText + "' needs a non-empty 'cycle' list");
    return h;
}

void Validate(const Reader& r, const Config& cfg)
{
    for (const auto& l : cfg.layouts)
    {
        std::set<std::string> seen;
        int primaries = 0;
        for (const auto& d : l.displays)
        {
            if (!cfg.monitors.count(d.monitor))
                r.Fail(d.line, "layout '" + l.name + "': unknown monitor '" + d.monitor + "'");
            if (!seen.insert(d.monitor).second)
                r.Fail(d.line, "layout '" + l.name + "': monitor '" + d.monitor + "' listed twice");
            if (d.primary)
                ++primaries;
        }
        if (primaries > 1)
            r.Fail(l.line, "layout '" + l.name + "' has more than one primary display");

        for (const auto& d : l.displays)
        {
            if (!d.duplicateOf.empty())
            {
                const DisplaySpec* src = l.Find(d.duplicateOf);
                if (!src || src == &d)
                    r.Fail(d.line, "duplicate-of '" + d.duplicateOf + "' must be another display in layout '" + l.name + "'");
                if (!src->duplicateOf.empty())
                    r.Fail(d.line, "duplicate-of '" + d.duplicateOf + "' is itself a duplicate; point at the source display");
                if (d.primary || d.position.anchor != Anchor::Auto || d.mode.Any())
                    r.Fail(d.line, "a duplicate display takes primary/position/mode from '" + d.duplicateOf + "'");
            }
            if (!d.position.relativeTo.empty())
            {
                const DisplaySpec* ref = l.Find(d.position.relativeTo);
                if (!ref || ref == &d)
                    r.Fail(d.line, "position refers to '" + d.position.relativeTo + "', which must be another display in layout '" + l.name + "'");
                if (!ref->duplicateOf.empty())
                    r.Fail(d.line, "position refers to '" + d.position.relativeTo + "', which is a duplicate; use '" + ref->duplicateOf + "'");
            }
        }

        // Relative positions must not form a loop.
        for (const auto& d : l.displays)
        {
            const DisplaySpec* cur = &d;
            for (size_t steps = 0; cur && !cur->position.relativeTo.empty(); ++steps)
            {
                if (steps > l.displays.size())
                    r.Fail(d.line, "layout '" + l.name + "': relative positions form a loop");
                cur = l.Find(cur->position.relativeTo);
            }
        }
    }

    std::vector<const HotkeySpec*> seenKeys;
    for (const auto& h : cfg.hotkeys)
    {
        for (const auto& name : h.cycle)
            if (!cfg.FindLayout(name))
                r.Fail(h.line, "hotkey '" + h.keysText + "': unknown layout '" + name + "'");
        for (const auto* other : seenKeys)
            if (other->hotkey == h.hotkey)
                r.Fail(h.line, "hotkey '" + h.keysText + "' is already used on line " + std::to_string(other->line));
        seenKeys.push_back(&h);
    }
}
} // namespace

const DisplaySpec& LayoutSpec::Primary() const
{
    for (const auto& d : displays)
        if (d.primary)
            return d;
    for (const auto& d : displays)
        if (d.duplicateOf.empty())
            return d;
    return displays.front();
}

const DisplaySpec* LayoutSpec::Find(std::string_view monitor) const
{
    for (const auto& d : displays)
        if (d.monitor == monitor)
            return &d;
    return nullptr;
}

const LayoutSpec* Config::FindLayout(std::string_view name) const
{
    for (const auto& l : layouts)
        if (l.name == name)
            return &l;
    return nullptr;
}

Config ParseConfig(std::string_view yaml, std::string_view fileName)
{
    InstallRymlCallbacks();
    std::string file(fileName);

    ryml::EventHandlerTree handler;
    ryml::Parser parser(&handler, ryml::ParserOptions().locations(true));
    Reader r(parser, file);
    Config cfg;
    try
    {
        ryml::Tree tree = ryml::parse_in_arena(&parser, ryml::to_csubstr(file),
                                               ryml::csubstr(yaml.data(), yaml.size()));
        ryml::ConstNodeRef root = tree.crootref();
        if (root.is_stream())
        {
            if (root.num_children() == 0)
                r.Fail(0, "config is empty");
            if (root.num_children() > 1)
                r.Fail(root[1], "config must contain a single YAML document");
            root = root[0];
        }
        if (!root.is_map() && !root.is_seq() && (!root.has_val() || root.val_is_null()))
            r.Fail(0, "config is empty");
        r.RequireMap(root, "the config file");

        for (ryml::ConstNodeRef sec : root.children())
        {
            std::string k = r.Key(sec);
            if (k == "version")
            {
                if (r.Int(sec, "version") != 1)
                    r.Fail(sec, "unsupported config version (expected 1)");
            }
            else if (k == "monitors")
            {
                if (sec.has_val() && sec.val_is_null())
                    continue;
                r.RequireMap(sec, "monitors");
                for (ryml::ConstNodeRef m : sec.children())
                {
                    std::string alias = r.Key(m);
                    if (cfg.monitors.count(alias))
                        r.Fail(m, "monitor alias '" + alias + "' defined twice");
                    cfg.monitors[alias] = ReadMonitor(r, m, alias);
                }
            }
            else if (k == "layouts")
            {
                if (sec.has_val() && sec.val_is_null())
                    continue;
                r.RequireMap(sec, "layouts");
                for (ryml::ConstNodeRef l : sec.children())
                {
                    std::string name = r.Key(l);
                    if (cfg.FindLayout(name))
                        r.Fail(l, "layout '" + name + "' defined twice");
                    cfg.layouts.push_back(ReadLayout(r, l, name));
                }
            }
            else if (k == "hotkeys")
            {
                if (sec.has_val() && sec.val_is_null())
                    continue;
                r.RequireSeq(sec, "hotkeys");
                for (ryml::ConstNodeRef h : sec.children())
                    cfg.hotkeys.push_back(ReadHotkey(r, h));
            }
            else if (k == "settings")
            {
                if (sec.has_val() && sec.val_is_null())
                    continue;
                r.RequireMap(sec, "settings");
                for (ryml::ConstNodeRef s : sec.children())
                {
                    std::string sk = r.Key(s);
                    if (sk == "notify")
                        cfg.settings.notify = r.Bool(s, "notify");
                    else if (sk == "start-with-windows")
                        cfg.settings.startWithWindows = r.Bool(s, "start-with-windows");
                    else
                        r.UnknownKey(s, "settings", "notify, start-with-windows");
                }
            }
            else
                r.UnknownKey(sec, "the config file", "version, monitors, layouts, hotkeys, settings");
        }
        Validate(r, cfg);
    }
    catch (const YamlError& e)
    {
        r.Fail(static_cast<int>(e.line), "YAML syntax error: " + e.message);
    }
    return cfg;
}

std::string YamlQuote(std::string_view s)
{
    bool plain = !s.empty();
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_'))
            plain = false;
    static const char* reserved[] = {"true", "false", "yes", "no", "on", "off", "null", "y", "n"};
    for (const char* w : reserved)
        if (EqualsIgnoreCase(s, w))
            plain = false;
    if (plain && !(s[0] >= '0' && s[0] <= '9') && s[0] != '-')
        return std::string(s);

    std::string out = "\"";
    for (char c : s)
    {
        if (c == '"' || c == '\\')
            out += '\\';
        out += c;
    }
    out += '"';
    return out;
}

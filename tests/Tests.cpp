// Minimal self-contained tests for the platform-independent logic.
#include "../src/Config.h"
#include "../src/Hotkeys.h"
#include "../src/Layout.h"

#include <windows.h>

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace
{
int g_failures = 0;
int g_checks = 0;

#define CHECK(cond)                                                                    \
    do                                                                                 \
    {                                                                                  \
        ++g_checks;                                                                    \
        if (!(cond))                                                                   \
        {                                                                              \
            ++g_failures;                                                              \
            std::printf("  FAILED %s:%d: %s\n", __FILE__, __LINE__, #cond);            \
        }                                                                              \
    } while (0)

std::string ConfigErrorOf(const std::string& yaml)
{
    try
    {
        ParseConfig(yaml, "t.yaml");
    }
    catch (const ConfigError& e)
    {
        return e.what();
    }
    return {};
}

void TestHotkeys()
{
    auto hk = ParseHotkey("ctrl+shift+f1");
    CHECK(hk && hk->modifiers == (MOD_CONTROL | MOD_SHIFT) && hk->vk == VK_F1);

    hk = ParseHotkey(" Win + Alt + Home ");
    CHECK(hk && hk->modifiers == (MOD_WIN | MOD_ALT) && hk->vk == VK_HOME);

    hk = ParseHotkey("ctrl+alt+numpad7");
    CHECK(hk && hk->vk == VK_NUMPAD7);

    hk = ParseHotkey("pause");
    CHECK(hk && hk->modifiers == 0 && hk->vk == VK_PAUSE);

    CHECK(!ParseHotkey("ctrl+"));
    CHECK(!ParseHotkey("ctrl+a+b"));
    CHECK(!ParseHotkey("ctrl+f25"));
    CHECK(!ParseHotkey("ctrl+ctrl+a"));
    CHECK(!ParseHotkey("shift"));

    CHECK(FormatHotkey(*ParseHotkey("shift+ctrl+f13")) == "Ctrl+Shift+F13");
    CHECK(FormatHotkey(*ParseHotkey("alt+pgdn")) == "Alt+PageDown");
}

const char* kExample = R"(
version: 1
monitors:
  mon1: { name: "DELL U2720Q" }
  mon2: { edid: "GSM:5BBF" }
  mon3: "LG TV"
layouts:
  only-2:
    displays:
      - mon2
  extend-1-2:
    displays:
      - { monitor: mon2, primary: true, mode: { refresh: 143.98 } }
      - { monitor: mon1, position: { left-of: mon2, align: bottom } }
  extend-1-2-3: [mon1, mon2, mon3]
  mirror:
    displays:
      - { monitor: mon2 }
      - { monitor: mon3, duplicate-of: mon2 }
hotkeys:
  - keys: ctrl+shift+f1
    cycle: [only-2, extend-1-2]
  - keys: ctrl+shift+f2
    cycle: extend-1-2-3
settings:
  notify: no
)";

void TestConfig()
{
    Config c = ParseConfig(kExample);
    CHECK(c.monitors.size() == 3);
    CHECK(c.monitors["mon3"].name == "LG TV");
    CHECK(c.layouts.size() == 4);
    CHECK(c.layouts[0].name == "only-2"); // file order is kept

    const LayoutSpec* l = c.FindLayout("extend-1-2");
    CHECK(l && l->displays.size() == 2);
    CHECK(l->Primary().monitor == "mon2");
    CHECK(l->displays[0].mode.refresh && *l->displays[0].mode.refresh > 143.9);
    CHECK(!l->displays[0].mode.width);
    CHECK(l->displays[1].position.anchor == Anchor::LeftOf);
    CHECK(l->displays[1].position.relativeTo == "mon2");
    CHECK(l->displays[1].position.align == Align::End);

    CHECK(c.FindLayout("extend-1-2-3")->displays.size() == 3);
    CHECK(c.FindLayout("extend-1-2-3")->Primary().monitor == "mon1");
    CHECK(c.FindLayout("mirror")->displays[1].duplicateOf == "mon2");

    CHECK(c.hotkeys.size() == 2);
    CHECK(c.hotkeys[1].cycle == std::vector<std::string>{"extend-1-2-3"});
    CHECK(!c.settings.notify);

    const std::string base = "monitors:\n  a: { edid: X }\n  b: { edid: Y }\nlayouts:\n";
    CHECK(ConfigErrorOf(base + "  l:\n    displays:\n      - { monitor: a, primary: true }\n      - { monitor: b, primary: true }\n")
              .find("more than one primary") != std::string::npos);
    CHECK(ConfigErrorOf(base + "  l:\n    displays:\n      - a\n      - { monitor: b, duplicate-of: a, position: { x: 0, y: 0 } }\n")
              .find("duplicate display") != std::string::npos);
    CHECK(ConfigErrorOf(base + "  l:\n    displays:\n      - { monitor: a, position: { left-of: b } }\n")
              .find("must be another display") != std::string::npos);
    CHECK(ConfigErrorOf(base + "  l: [a]\nhotkeys:\n  - { keys: ctrl+f1, cycle: [l] }\n  - { keys: Control+F1, cycle: [l] }\n")
              .find("already used") != std::string::npos);
    CHECK(ConfigErrorOf(base + "  l:\n    displays:\n      - { monitor: a, position: { x: 1 } }\n")
              .find("t.yaml:7:") == 0);
}

void TestPositions()
{
    Config c = ParseConfig(kExample);
    std::map<std::string, Size> sizes{{"mon1", {1920, 1080}}, {"mon2", {2560, 1440}}, {"mon3", {3840, 2160}}};

    auto p = ComputePositions(*c.FindLayout("extend-1-2"), sizes);
    CHECK((p["mon2"] == Point{0, 0}));
    CHECK((p["mon1"] == Point{-1920, 360})); // bottom-aligned

    p = ComputePositions(*c.FindLayout("extend-1-2-3"), sizes);
    CHECK((p["mon1"] == Point{0, 0}));
    CHECK((p["mon2"] == Point{1920, 0}));
    CHECK((p["mon3"] == Point{4480, 0}));

    p = ComputePositions(*c.FindLayout("mirror"), sizes);
    CHECK((p["mon3"] == p["mon2"]));

    // Primary listed last is still normalised to (0,0); above/centred.
    Config c2 = ParseConfig("monitors: { a: X, b: Y }\nlayouts:\n  l:\n    displays:\n"
                            "      - { monitor: a, position: { above: b, align: center } }\n"
                            "      - { monitor: b, primary: true, position: { x: 500, y: 500 } }\n");
    p = ComputePositions(c2.layouts[0], {{"a", {1000, 500}}, {"b", {2000, 1000}}});
    CHECK((p["b"] == Point{0, 0}));
    CHECK((p["a"] == Point{500, -500}));
}

void TestChooseMode()
{
    std::vector<DisplayMode> modes{{1920, 1080, 60, 32},  {1920, 1080, 144, 32}, {2560, 1440, 60, 32},
                                   {2560, 1440, 144, 32}, {2560, 1440, 165, 32}, {2560, 1440, 59, 32}};
    DisplayMode cur{2560, 1440, 60, 32};

    ModeSpec refreshOnly;
    refreshOnly.refresh = 143.98;
    CHECK((ChooseMode(modes, refreshOnly, cur) == DisplayMode{2560, 1440, 144, 32}));

    ModeSpec res;
    res.width = 1920;
    res.height = 1080;
    CHECK((ChooseMode(modes, res, cur) == DisplayMode{1920, 1080, 60, 32})); // keeps current refresh

    ModeSpec ntsc;
    ntsc.refresh = 59.94;
    CHECK((ChooseMode(modes, ntsc, cur) == DisplayMode{2560, 1440, 60, 32}));

    ModeSpec none;
    none.width = 3840;
    CHECK(!ChooseMode(modes, none, cur));
}

void TestCycle()
{
    Topology only2{{{"mon2"}}, "mon2"};
    Topology ext12{{{"mon1"}, {"mon2"}}, "mon2"};
    Topology ext12p1{{{"mon1"}, {"mon2"}}, "mon1"};
    std::vector<Topology> cycle{only2, ext12};

    CHECK(ChooseNextInCycle(cycle, only2, std::nullopt) == 1);
    CHECK(ChooseNextInCycle(cycle, ext12, std::nullopt) == 0);  // wraps
    CHECK(ChooseNextInCycle(cycle, std::nullopt, std::nullopt) == 0);
    CHECK(ChooseNextInCycle(cycle, Topology{{{"mon3"}}, "mon3"}, size_t{0}) == 1); // unknown state: continue
    CHECK(ChooseNextInCycle({only2}, only2, std::nullopt) == 0);  // single item re-applies

    // Same monitors, different primary: identified by primary, or by what was applied last.
    std::vector<Topology> swap{ext12, ext12p1};
    CHECK(ChooseNextInCycle(swap, ext12p1, std::nullopt) == 0);
    CHECK(ChooseNextInCycle(swap, ext12, size_t{1}) == 0);
    CHECK(ChooseNextInCycle(swap, ext12, size_t{0}) == 1);
}
} // namespace

int main()
{
    const std::pair<const char*, std::function<void()>> tests[] = {
        {"hotkeys", TestHotkeys}, {"config", TestConfig}, {"positions", TestPositions},
        {"choose mode", TestChooseMode}, {"cycle", TestCycle},
    };
    for (const auto& [name, fn] : tests)
    {
        std::printf("%s\n", name);
        try
        {
            fn();
        }
        catch (const std::exception& e)
        {
            ++g_failures;
            std::printf("  FAILED: unexpected exception: %s\n", e.what());
        }
    }
    std::printf("\n%d checks, %d failures\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}

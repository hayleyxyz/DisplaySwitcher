#include "App.h"
#include "Config.h"
#include "DisplayConfig.h"
#include "Util.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <cstdio>
#include <optional>
#include <stdexcept>
#include <vector>

namespace
{
const char kUsage[] =
    "DisplaySwitcher - switch monitor layouts with hotkeys\n"
    "\n"
    "Usage:\n"
    "  DisplaySwitcher.exe [--config <file>]            run in the system tray (default)\n"
    "  DisplaySwitcher.exe --console [--config <file>]  run with a log console window\n"
    "  DisplaySwitcher.exe --list                       list connected monitors and their IDs\n"
    "  DisplaySwitcher.exe --capture [name]             print the current layout as YAML\n"
    "  DisplaySwitcher.exe --apply <layout> [--dry-run] apply a layout from the config once\n"
    "  DisplaySwitcher.exe --check                      validate the config file\n"
    "\n"
    "Config search order: --config, config.yaml next to the exe, %APPDATA%\\DisplaySwitcher\\config.yaml\n";

// GUI-subsystem process: hook stdout up to the parent console (or a pipe/file if redirected).
void AttachOutput(bool newConsole)
{
    if (newConsole)
    {
        FreeConsole();
        AllocConsole();
    }
    else
    {
        HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
        bool redirected = out && out != INVALID_HANDLE_VALUE && GetFileType(out) != FILE_TYPE_UNKNOWN &&
                          GetFileType(out) != FILE_TYPE_CHAR;
        if (redirected)
            return; // the CRT already writes to the inherited pipe/file
        if (!AttachConsole(ATTACH_PARENT_PROCESS))
            return;
    }
    FILE* f = nullptr;
    freopen_s(&f, "CONOUT$", "w", stdout);
    freopen_s(&f, "CONOUT$", "w", stderr);
    SetConsoleOutputCP(CP_UTF8);
    // The shell has already printed its prompt; start on a fresh line.
    if (!newConsole)
        std::fputs("\n", stdout);
}

std::filesystem::path DefaultConfigPath()
{
    std::filesystem::path local = ExecutablePath().parent_path() / "config.yaml";
    std::error_code ec;
    if (std::filesystem::exists(local, ec))
        return local;
    PWSTR appData = nullptr;
    std::filesystem::path path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData)))
        path = std::filesystem::path(appData) / "DisplaySwitcher" / "config.yaml";
    else
        path = local;
    CoTaskMemFree(appData);
    return path;
}

std::optional<Config> TryLoadConfig(const std::filesystem::path& path, bool required)
{
    auto text = ReadTextFile(path);
    if (!text)
    {
        if (required)
            throw std::runtime_error("cannot read config file " + Narrow(path.wstring()));
        return std::nullopt;
    }
    try
    {
        return ParseConfig(*text, Narrow(path.filename().wstring()));
    }
    catch (const ConfigError& e)
    {
        if (required)
            throw;
        Log(std::string("(ignoring config: ") + e.what() + ")");
        return std::nullopt;
    }
}

struct Args
{
    std::optional<std::filesystem::path> config;
    bool console = false, list = false, capture = false, dryRun = false, check = false, help = false;
    std::string captureName = "captured";
    std::optional<std::string> apply;
};

Args ParseArgs(int argc, wchar_t** argv)
{
    Args a;
    for (int i = 1; i < argc; ++i)
    {
        std::wstring arg = argv[i];
        auto next = [&]() -> std::wstring {
            if (i + 1 >= argc)
                throw std::invalid_argument(Narrow(arg) + " needs a value");
            return argv[++i];
        };
        if (arg == L"--config" || arg == L"-c")
            a.config = next();
        else if (arg == L"--console")
            a.console = true;
        else if (arg == L"--list" || arg == L"-l")
            a.list = true;
        else if (arg == L"--capture")
        {
            a.capture = true;
            if (i + 1 < argc && argv[i + 1][0] != L'-')
                a.captureName = Narrow(argv[++i]);
        }
        else if (arg == L"--apply")
            a.apply = Narrow(next());
        else if (arg == L"--dry-run")
            a.dryRun = true;
        else if (arg == L"--check")
            a.check = true;
        else if (arg == L"--help" || arg == L"-h" || arg == L"/?")
            a.help = true;
        else
            throw std::invalid_argument("unknown argument '" + Narrow(arg) + "'");
    }
    if (a.dryRun && !a.apply)
        throw std::invalid_argument("--dry-run only applies to --apply");
    return a;
}

int RunCli(const Args& a)
{
    std::filesystem::path configPath = a.config ? *a.config : DefaultConfigPath();
    if (a.help)
    {
        std::fputs(kUsage, stdout);
        return 0;
    }
    if (a.check)
    {
        Config cfg = *TryLoadConfig(configPath, true);
        Log("OK: " + Narrow(configPath.wstring()) + " has " + std::to_string(cfg.monitors.size()) + " monitors, " +
            std::to_string(cfg.layouts.size()) + " layouts, " + std::to_string(cfg.hotkeys.size()) + " hotkeys");
        auto monitors = EnumerateMonitors();
        for (const auto& [alias, match] : cfg.monitors)
        {
            std::string err;
            if (!FindMonitor(monitors, match, &err))
                Log("  warning: monitor '" + alias + "' " + err);
        }
        return 0;
    }
    if (a.list)
    {
        auto cfg = TryLoadConfig(configPath, false);
        std::fputs(DescribeMonitors(EnumerateMonitors(), cfg ? &*cfg : nullptr).c_str(), stdout);
        return 0;
    }
    if (a.capture)
    {
        auto cfg = TryLoadConfig(configPath, false);
        std::fputs(CaptureLayoutYaml(EnumerateMonitors(), cfg ? &*cfg : nullptr, a.captureName).c_str(), stdout);
        return 0;
    }
    if (a.apply)
    {
        Config cfg = *TryLoadConfig(configPath, true);
        const LayoutSpec* layout = cfg.FindLayout(*a.apply);
        if (!layout)
            throw std::runtime_error("no layout named '" + *a.apply + "' in " + Narrow(configPath.wstring()));
        for (const auto& w : ApplyLayout(cfg, *layout, a.dryRun))
            Log("warning: " + w);
        Log(a.dryRun ? "Windows accepts layout '" + layout->name + "' (nothing was changed)"
                     : "Applied layout '" + layout->name + "'");
        return 0;
    }
    return -1;
}
} // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);

    int argc = 0;
    wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    Args args;
    try
    {
        args = ParseArgs(argc, argv);
    }
    catch (const std::exception& e)
    {
        AttachOutput(false);
        std::fprintf(stderr, "error: %s\n\n%s", e.what(), kUsage);
        return 2;
    }
    LocalFree(argv);

    bool cli = args.help || args.list || args.capture || args.apply || args.check;
    if (cli)
    {
        AttachOutput(false);
        try
        {
            return RunCli(args);
        }
        catch (const std::exception& e)
        {
            std::fprintf(stderr, "error: %s\n", e.what());
            return 1;
        }
    }

    if (args.console)
        AttachOutput(true);

    AppOptions options;
    options.configExplicit = args.config.has_value();
    options.configPath = args.config ? std::filesystem::absolute(*args.config) : DefaultConfigPath();
    options.console = args.console;
    return RunApp(options);
}

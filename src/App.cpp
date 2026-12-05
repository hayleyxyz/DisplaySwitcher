#include "App.h"
#include "Config.h"
#include "DisplayConfig.h"
#include "Layout.h"
#include "Util.h"

#include <windows.h>
#include <shellapi.h>

#include <optional>
#include <stdexcept>
#include <vector>

namespace
{
constexpr wchar_t kWindowClass[] = L"DisplaySwitcher.HiddenWindow";
constexpr wchar_t kMutexName[] = L"Local\\DisplaySwitcher.SingleInstance";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"DisplaySwitcher";

constexpr UINT WM_TRAY = WM_APP + 1;
constexpr UINT WM_RELOAD_REQUEST = WM_APP + 2;

enum MenuId : UINT
{
    IdReload = 1,
    IdOpenConfig,
    IdCopyLayout,
    IdCopyMonitors,
    IdStartWithWindows,
    IdExit,
    IdLayoutBase = 1000,
};

HWND g_hwnd = nullptr;

bool IsStartWithWindows()
{
    return RegGetValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, RRF_RT_REG_SZ, nullptr, nullptr, nullptr) == ERROR_SUCCESS;
}

bool CopyToClipboard(HWND hwnd, const std::string& text)
{
    std::wstring w = Widen(text);
    if (!OpenClipboard(hwnd))
        return false;
    EmptyClipboard();
    bool ok = false;
    if (HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, (w.size() + 1) * sizeof(wchar_t)))
    {
        memcpy(GlobalLock(mem), w.c_str(), (w.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(mem);
        ok = SetClipboardData(CF_UNICODETEXT, mem) != nullptr;
        if (!ok)
            GlobalFree(mem);
    }
    CloseClipboard();
    return ok;
}

class App
{
public:
    explicit App(const AppOptions& options) : m_options(options) {}

    int Run()
    {
        HINSTANCE inst = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = &App::WndProcThunk;
        wc.hInstance = inst;
        wc.lpszClassName = kWindowClass;
        RegisterClassExW(&wc);
        // A hidden (never shown) top-level window, so a second instance can find it with FindWindow.
        m_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW, kWindowClass, L"DisplaySwitcher", WS_POPUP, 0, 0, 0, 0, nullptr,
                                 nullptr, inst, this);
        if (!m_hwnd)
        {
            Log("Failed to create the message window");
            return 1;
        }
        g_hwnd = m_hwnd;

        m_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
        AddTrayIcon();
        EnsureConfigExists();
        LoadConfig(true);

        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0)
        {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        RemoveTrayIcon();
        return 0;
    }

private:
    static LRESULT CALLBACK WndProcThunk(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        if (msg == WM_NCCREATE)
            SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                              reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
        auto* self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (self)
            return self->WndProc(hwnd, msg, wp, lp);
        return DefWindowProcW(hwnd, msg, wp, lp);
    }

    LRESULT WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
    {
        switch (msg)
        {
        case WM_HOTKEY:
            if (wp >= 1 && wp <= m_config.hotkeys.size())
                OnHotkey(static_cast<size_t>(wp - 1));
            return 0;
        case WM_TRAY:
            if (lp == WM_RBUTTONUP || lp == WM_LBUTTONUP || lp == WM_CONTEXTMENU)
                ShowMenu();
            return 0;
        case WM_RELOAD_REQUEST:
            LoadConfig(false);
            return 0;
        case WM_COMMAND:
            OnCommand(LOWORD(wp));
            return 0;
        case WM_CLOSE:
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            UnregisterHotkeys();
            PostQuitMessage(0);
            return 0;
        default:
            if (msg == m_taskbarCreated && m_taskbarCreated != 0)
            {
                AddTrayIcon(); // Explorer restarted
                return 0;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        }
    }

    // ---- tray ---------------------------------------------------------------------------------

    void AddTrayIcon()
    {
        m_nid = {sizeof(m_nid)};
        m_nid.hWnd = m_hwnd;
        m_nid.uID = 1;
        m_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
        m_nid.uCallbackMessage = WM_TRAY;
        HICON icon = nullptr;
        ExtractIconExW(L"shell32.dll", 15, nullptr, &icon, 1);
        m_nid.hIcon = icon ? icon : LoadIconW(nullptr, IDI_APPLICATION);
        wcscpy_s(m_nid.szTip, L"DisplaySwitcher");
        Shell_NotifyIconW(NIM_ADD, &m_nid);
    }

    void RemoveTrayIcon() { Shell_NotifyIconW(NIM_DELETE, &m_nid); }

    void Notify(const std::string& text, bool error)
    {
        Log((error ? "[error] " : "") + text);
        if (!error && !m_config.settings.notify)
            return;
        NOTIFYICONDATAW n = m_nid;
        n.uFlags = NIF_INFO;
        n.dwInfoFlags = (error ? NIIF_ERROR : NIIF_INFO) | NIIF_NOSOUND;
        wcsncpy_s(n.szInfoTitle, error ? L"DisplaySwitcher error" : L"DisplaySwitcher", _TRUNCATE);
        wcsncpy_s(n.szInfo, Widen(text).c_str(), _TRUNCATE);
        Shell_NotifyIconW(NIM_MODIFY, &n);
    }

    void ShowMenu()
    {
        HMENU menu = CreatePopupMenu();
        HMENU layouts = CreatePopupMenu();
        for (size_t i = 0; i < m_config.layouts.size(); ++i)
            AppendMenuW(layouts, MF_STRING, IdLayoutBase + i, Widen(m_config.layouts[i].name).c_str());
        if (m_config.layouts.empty())
            AppendMenuW(layouts, MF_STRING | MF_GRAYED, 0, L"(no layouts in config)");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(layouts), L"Apply layout");

        HMENU hotkeys = CreatePopupMenu();
        for (const auto& h : m_config.hotkeys)
        {
            std::string text = FormatHotkey(h.hotkey) + "\t";
            for (size_t i = 0; i < h.cycle.size(); ++i)
                text += (i ? " \xE2\x86\x92 " : "") + h.cycle[i];
            AppendMenuW(hotkeys, MF_STRING | MF_GRAYED, 0, Widen(text).c_str());
        }
        if (m_config.hotkeys.empty())
            AppendMenuW(hotkeys, MF_STRING | MF_GRAYED, 0, L"(no hotkeys in config)");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(hotkeys), L"Hotkeys");

        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, IdReload, L"Reload config");
        AppendMenuW(menu, MF_STRING, IdOpenConfig, L"Open config");
        AppendMenuW(menu, MF_STRING, IdCopyLayout, L"Copy current layout as YAML");
        AppendMenuW(menu, MF_STRING, IdCopyMonitors, L"Copy monitor list");
        AppendMenuW(menu, MF_STRING | (IsStartWithWindows() ? MF_CHECKED : 0), IdStartWithWindows, L"Start with Windows");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, IdExit, L"Exit");

        POINT pt;
        GetCursorPos(&pt);
        SetForegroundWindow(m_hwnd);
        TrackPopupMenu(menu, TPM_RIGHTBUTTON, pt.x, pt.y, 0, m_hwnd, nullptr);
        PostMessageW(m_hwnd, WM_NULL, 0, 0);
        DestroyMenu(menu);
    }

    void OnCommand(UINT id)
    {
        try
        {
            switch (id)
            {
            case IdReload:
                LoadConfig(false);
                break;
            case IdOpenConfig:
                OpenConfig();
                break;
            case IdCopyLayout:
            {
                const Config* cfg = m_loaded ? &m_config : nullptr;
                if (CopyToClipboard(m_hwnd, CaptureLayoutYaml(EnumerateMonitors(), cfg, "captured")))
                    Notify("Current layout copied to the clipboard as YAML", false);
                break;
            }
            case IdCopyMonitors:
                if (CopyToClipboard(m_hwnd, DescribeMonitors(EnumerateMonitors(), m_loaded ? &m_config : nullptr)))
                    Notify("Monitor list copied to the clipboard", false);
                break;
            case IdStartWithWindows:
                SetStartWithWindows(!IsStartWithWindows());
                break;
            case IdExit:
                DestroyWindow(m_hwnd);
                break;
            default:
                if (id >= IdLayoutBase && id < IdLayoutBase + m_config.layouts.size())
                    ApplyNamed(m_config.layouts[id - IdLayoutBase]);
                break;
            }
        }
        catch (const std::exception& e)
        {
            Notify(e.what(), true);
        }
    }

    void OpenConfig()
    {
        auto r = reinterpret_cast<INT_PTR>(
            ShellExecuteW(nullptr, L"open", m_options.configPath.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        if (r <= 32)
            ShellExecuteW(nullptr, L"open", L"notepad.exe", (L"\"" + m_options.configPath.wstring() + L"\"").c_str(),
                          nullptr, SW_SHOWNORMAL);
    }

    void SetStartWithWindows(bool enable)
    {
        if (enable)
        {
            std::wstring cmd = L"\"" + ExecutablePath().wstring() + L"\"";
            if (m_options.configExplicit)
                cmd += L" --config \"" + std::filesystem::absolute(m_options.configPath).wstring() + L"\"";
            LSTATUS s = RegSetKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue, REG_SZ, cmd.c_str(),
                                        static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
            if (s != ERROR_SUCCESS)
                Notify("Could not enable start with Windows (error " + std::to_string(s) + ")", true);
        }
        else
        {
            LSTATUS s = RegDeleteKeyValueW(HKEY_CURRENT_USER, kRunKey, kRunValue);
            if (s != ERROR_SUCCESS && s != ERROR_FILE_NOT_FOUND)
                Notify("Could not disable start with Windows (error " + std::to_string(s) + ")", true);
        }
    }

    // ---- config & hotkeys ---------------------------------------------------------------------

    void EnsureConfigExists()
    {
        std::error_code ec;
        if (std::filesystem::exists(m_options.configPath, ec))
            return;
        try
        {
            if (WriteTextFile(m_options.configPath, StarterConfigText()))
                Notify("Created a starter config at " + Narrow(m_options.configPath.wstring()) +
                           ". Right-click the tray icon > Open config to edit it.",
                       false);
        }
        catch (const std::exception& e)
        {
            Notify(std::string("Could not create a starter config: ") + e.what(), true);
        }
    }

    void LoadConfig(bool initial)
    {
        auto text = ReadTextFile(m_options.configPath);
        if (!text)
        {
            Notify("Cannot read config file " + Narrow(m_options.configPath.wstring()), true);
            return;
        }
        try
        {
            Config cfg = ParseConfig(*text, Narrow(m_options.configPath.filename().wstring()));
            UnregisterHotkeys();
            m_config = std::move(cfg);
            m_loaded = true;
            m_lastApplied.assign(m_config.hotkeys.size(), std::nullopt);
        }
        catch (const ConfigError& e)
        {
            Notify(std::string(e.what()) + (m_loaded ? "\nKeeping the previous config." : ""), true);
            return;
        }

        std::string failures = RegisterHotkeys();
        if (m_config.settings.startWithWindows && *m_config.settings.startWithWindows != IsStartWithWindows())
            SetStartWithWindows(*m_config.settings.startWithWindows);

        if (!failures.empty())
            Notify("These hotkeys are already in use by another program: " + failures, true);
        else if (!initial || m_options.console)
            Notify("Config loaded: " + std::to_string(m_config.layouts.size()) + " layouts, " +
                       std::to_string(m_config.hotkeys.size()) + " hotkeys",
                   false);
    }

    std::string RegisterHotkeys()
    {
        std::string failures;
        for (size_t i = 0; i < m_config.hotkeys.size(); ++i)
        {
            const auto& h = m_config.hotkeys[i];
            if (RegisterHotKey(m_hwnd, static_cast<int>(i + 1), h.hotkey.modifiers | MOD_NOREPEAT, h.hotkey.vk))
                m_registered.push_back(static_cast<int>(i + 1));
            else
                failures += (failures.empty() ? "" : ", ") + FormatHotkey(h.hotkey);
        }
        return failures;
    }

    void UnregisterHotkeys()
    {
        for (int id : m_registered)
            UnregisterHotKey(m_hwnd, id);
        m_registered.clear();
    }

    // ---- applying layouts ---------------------------------------------------------------------

    std::optional<std::string> MissingMonitor(const LayoutSpec& layout, const std::vector<Monitor>& monitors) const
    {
        for (const auto& d : layout.displays)
        {
            std::string err;
            if (!FindMonitor(monitors, m_config.monitors.at(d.monitor), &err))
                return "'" + d.monitor + "' " + err;
        }
        return std::nullopt;
    }

    void Apply(const LayoutSpec& layout)
    {
        Log("Applying layout '" + layout.name + "'");
        auto warnings = ApplyLayout(m_config, layout, false);

        for (size_t i = 0; i < m_config.hotkeys.size(); ++i)
        {
            const auto& cycle = m_config.hotkeys[i].cycle;
            for (size_t j = 0; j < cycle.size(); ++j)
                if (cycle[j] == layout.name)
                    m_lastApplied[i] = j;
        }

        std::string text = "Layout: " + layout.name;
        for (const auto& w : warnings)
            text += "\n" + w;
        Notify(text, !warnings.empty());
    }

    void ApplyNamed(const LayoutSpec& layout)
    {
        if (auto missing = MissingMonitor(layout, EnumerateMonitors()))
            throw std::runtime_error("Cannot apply '" + layout.name + "': monitor " + *missing);
        Apply(layout);
    }

    void OnHotkey(size_t index)
    {
        const HotkeySpec& hk = m_config.hotkeys[index];
        Log("Hotkey " + FormatHotkey(hk.hotkey));
        try
        {
            auto monitors = EnumerateMonitors();
            std::vector<const LayoutSpec*> layouts;
            std::vector<Topology> topologies;
            for (const auto& name : hk.cycle)
            {
                layouts.push_back(m_config.FindLayout(name));
                topologies.push_back(TopologyOf(*layouts.back()));
            }
            size_t start = ChooseNextInCycle(topologies, CurrentTopology(m_config, monitors), m_lastApplied[index]);

            // Skip layouts that need a monitor that isn't plugged in.
            std::string skipped;
            for (size_t k = 0; k < layouts.size(); ++k)
            {
                size_t i = (start + k) % layouts.size();
                if (auto missing = MissingMonitor(*layouts[i], monitors))
                {
                    skipped += "\n'" + layouts[i]->name + "': monitor " + *missing;
                    continue;
                }
                m_lastApplied[index] = i;
                Apply(*layouts[i]);
                return;
            }
            Notify("No layout for " + FormatHotkey(hk.hotkey) + " can be applied:" + skipped, true);
        }
        catch (const std::exception& e)
        {
            Notify(e.what(), true);
        }
    }

    AppOptions m_options;
    HWND m_hwnd = nullptr;
    NOTIFYICONDATAW m_nid{};
    UINT m_taskbarCreated = 0;
    Config m_config;
    bool m_loaded = false;
    std::vector<std::optional<size_t>> m_lastApplied;
    std::vector<int> m_registered;
};

BOOL WINAPI ConsoleCtrlHandler(DWORD)
{
    if (g_hwnd)
        PostMessageW(g_hwnd, WM_CLOSE, 0, 0);
    Sleep(2000); // give the message loop time to remove the tray icon
    return TRUE;
}
} // namespace

std::string StarterConfigText()
{
    std::string captured;
    try
    {
        captured = CaptureLayoutYaml(EnumerateMonitors(), nullptr, "current");
    }
    catch (const std::exception&)
    {
        captured = "monitors: {}\nlayouts: {}\n";
    }
    return "# DisplaySwitcher config. See README.md for the full format.\n"
           "# Run `DisplaySwitcher.exe --list` (or tray menu > Copy monitor list) to see connected monitors.\n"
           "version: 1\n\n" +
           captured +
           "\n# Each hotkey cycles through its list of layouts. For example:\n"
           "#   - keys: ctrl+shift+f1\n"
           "#     cycle: [current, another-layout]\n"
           "hotkeys: []\n\n"
           "settings:\n"
           "  notify: true\n";
}

int RunApp(const AppOptions& options)
{
    HANDLE mutex = CreateMutexW(nullptr, FALSE, kMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS)
    {
        // Already running: ask that instance to reload its config instead.
        if (HWND existing = FindWindowW(kWindowClass, nullptr))
            PostMessageW(existing, WM_RELOAD_REQUEST, 0, 0);
        Log("DisplaySwitcher is already running; asked it to reload its config.");
        if (mutex)
            CloseHandle(mutex);
        return 0;
    }

    if (options.console)
    {
        SetConsoleCtrlHandler(&ConsoleCtrlHandler, TRUE);
        Log("DisplaySwitcher running. Config: " + Narrow(options.configPath.wstring()));
        Log("Press Ctrl+C or close this window to exit.");
    }

    App app(options);
    int code = app.Run();
    if (mutex)
        CloseHandle(mutex);
    return code;
}

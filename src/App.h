#pragma once

#include <filesystem>
#include <string>

struct AppOptions
{
    std::filesystem::path configPath;
    bool configExplicit = false; // passed with --config (kept in the start-with-Windows command)
    bool console = false;        // log to a console window
};

// Runs the hotkey/tray message loop. Returns the process exit code.
int RunApp(const AppOptions& options);

// Text for a starter config describing the current desktop.
std::string StarterConfigText();

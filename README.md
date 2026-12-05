# DisplaySwitcher

A small Windows tray app that switches monitor arrangements with global hotkeys. You define layouts in a YAML file. Each hotkey cycles through its own list of layouts.

## Building

Open `DisplaySwitcher.slnx` in Visual Studio 2026 (toolset v145) and build `x64`, or run:

```powershell
msbuild DisplaySwitcher.slnx /p:Configuration=Release /p:Platform=x64
```

The output is `x64\Release\DisplaySwitcher.exe`. There are no external dependencies: [rapidyaml](https://github.com/biojppm/rapidyaml) is vendored as a single header in `third_party/rapidyaml` (MIT licence).

The unit tests (`tests/`) build to `x64\<Config>\DisplaySwitcher.Tests.exe`.

## Usage

```text
DisplaySwitcher.exe [--config <file>]            run in the system tray (default)
DisplaySwitcher.exe --console [--config <file>]  run with a log console window
DisplaySwitcher.exe --list                       list connected monitors and their IDs
DisplaySwitcher.exe --capture [name]             print the current layout as YAML
DisplaySwitcher.exe --apply <layout> [--dry-run] apply a layout once (dry run = only ask Windows to validate it)
DisplaySwitcher.exe --check                      validate the config file
```

The app looks for its config in this order:
1. The file passed with `--config`.
2. `config.yaml` next to the exe.
3. `%APPDATA%\DisplaySwitcher\config.yaml`.

On first run, a starter config describing your current setup is created in `%APPDATA%`.

Starting the exe while it is already running makes the running copy reload its config.

The tray menu has these items:
- **Apply layout**
- **Hotkeys** (a summary)
- **Reload config**
- **Open config**
- **Copy current layout as YAML**
- **Copy monitor list**
- **Start with Windows**
- **Exit**

> The exe is a GUI-subsystem app. From PowerShell, pipe CLI output (`.\DisplaySwitcher.exe --list | Out-Host`) so the shell waits for it.

### Getting started

1. Run `DisplaySwitcher.exe --list` to see each monitor's `name`, `edid` and, for identical models, `instance`.
2. Arrange your monitors in Windows Settings the way you want a layout. Then run `DisplaySwitcher.exe --capture my-layout`, or use the tray item *Copy current layout as YAML*, and paste the result into your config.
3. Add hotkeys and choose *Reload config* from the tray menu.

## Config format

See [config.example.yaml](config.example.yaml) for a fully commented example.

```yaml
version: 1

monitors:                         # aliases for physical monitors
  mon1: { name: "DELL U2720Q" }
  mon2: { edid: "GSM:5BBF" }
  mon3: { edid: "AOC:B403", instance: 2 }

layouts:                          # complete arrangements; unlisted monitors are turned off
  only-2:
    displays:
      - mon2
  extend-1-2:
    displays:
      - { monitor: mon2, primary: true }
      - { monitor: mon1, position: { left-of: mon2 } }
  extend-1-2-3:
    displays:
      - { monitor: mon2, primary: true, mode: { refresh: 165 } }
      - { monitor: mon1, position: { left-of: mon2 } }
      - { monitor: mon3, position: { right-of: mon2, align: center } }

hotkeys:
  - keys: ctrl+shift+f1
    cycle: [only-2, extend-1-2]
  - keys: ctrl+shift+f2
    cycle: [extend-1-2-3]

settings:
  notify: true
  start-with-windows: false
```

### `monitors`

| Field      | Meaning |
|------------|---------|
| `name`     | The EDID friendly name, as shown by `--list`. |
| `edid`     | The manufacturer and product code, `MFG:PROD`. |
| `path`     | The exact device path. This is the most specific option. |
| `instance` | A 1-based index that tells identical monitors apart. They are ordered by the port they're connected to. |

Every field you give must match. `alias: "Name"` is shorthand for `alias: { name: "Name" }`.

### `layouts`

Each display entry has these fields; only `monitor` is required.

| Field          | Meaning |
|----------------|---------|
| `monitor`      | The monitor alias. `- mon2` is shorthand for `- { monitor: mon2 }`. |
| `primary`      | `true` makes this the primary display. Default: the first listed display is primary. |
| `position`     | `{ x, y }`, or `{ left-of \| right-of \| above \| below: <alias>, align: top\|center\|bottom\|left\|right }`. Default: right of the previous display, top-aligned. Positions are normalised so the primary display is at (0,0). |
| `mode`         | `{ width, height, refresh }`, where any subset is allowed. Missing values keep the current setting, and the closest supported mode is used. If you leave `mode` out entirely, Windows restores the mode it last used for that arrangement. |
| `duplicate-of` | Mirrors another display in the same layout. Both monitors must be on the same graphics card. |

`name: [mon1, mon2]` is shorthand for a layout with those displays side by side.

### `hotkeys`

Each hotkey has `keys` (for example `ctrl+shift+f1`) and `cycle` (a list of layout names, or a single name).

Pressing the hotkey:
1. Finds the layout in its list that matches the current setup: the same monitors on, and the same mirror groups. If more than one layout matches, it prefers the one with the current primary display.
2. Applies the next layout in the list, wrapping round at the end. If no layout matches, it applies the first one.

Layouts that need a monitor which isn't connected are skipped.

**Modifiers:** `ctrl`, `shift`, `alt` and `win`.

**Keys:**
- `a`–`z`, `0`–`9`, `f1`–`f24`, `numpad0`–`numpad9`
- `home`, `end`, `insert`, `delete`, `pageup`, `pagedown`
- `up`, `down`, `left`, `right`
- `space`, `enter`, `tab`, `esc`, `backspace`, `pause`, `printscreen`, `scrolllock`
- `plus`, `minus`, `comma`, `period`, `semicolon`, `slash`, `backslash`, `backtick`, `quote`, `lbracket`, `rbracket`
- `numpadadd`, `numpadsubtract`, `numpadmultiply`, `numpaddivide`, `numpaddecimal`

### `settings`

| Key                  | Default | Meaning |
|----------------------|---------|---------|
| `notify`             | `true`  | Show a notification after switching. Errors are always shown. |
| `start-with-windows` | (unset) | When set, forces the `HKCU\...\Run` entry on or off. It can also be toggled from the tray menu. |

## How it works

1. **Topology.** The CCD API (`QueryDisplayConfig` / `SetDisplayConfig`) turns monitors on or off and sets up extend or duplicate groups. The arrangement is saved to Windows' display database.
2. **Modes, positions and primary.** `ChangeDisplaySettingsEx` then applies these.

Windows validates every change. A rejected arrangement is reported as an error and nothing is changed.

DPI scaling and HDR are not part of the supported display APIs, so they are not handled.

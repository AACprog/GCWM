# GCWM

GCWM is a small Wayland tiling compositor written in C++20. It uses wlroots 0.20 for backends, rendering, input, and the scene graph. Application windows use the xdg-shell protocol.

## Features

- Master-and-stack tiling on every connected output.
- One large master window and a vertical stack; a single window uses the output.
- Nine numbered workspaces per output, with independent active workspaces, window transfer, and persistent floating/stack state.
- Per-output master width adjustment from 20% to 80%, initially 55%, adjacent-window swapping, and proportional right-column height adjustment.
- Eight-pixel outer and inter-window gaps.
- Automatic left-to-right output placement and window reassignment after hot-unplug.
- Keyboard focus, click-to-focus, fullscreen windows, xdg-shell popups, clipboard selection, and pointer scrolling.
- Floating windows with explicit or relative sizing, persistent positions, Alt-drag and client-requested move/resize, server-side xdg-decoration negotiation, focused-window accent borders, and configurable colors and hotkeys.
- Layer-shell panels, launchers, and popups, including exclusive-zone handling that keeps tiled windows below the status bar.
- Automatic Waybar startup and a Fuzzel application launcher on Alt+Ctrl+Return, with matching example themes.
- Local datagram IPC for status and window-management commands.
- A localhost Go HTTP service for window sizing, application launching, system metrics, and power management.
- Hardware DRM, nested Wayland/X11, and headless operation through wlroots backends.

## Dependencies

Required build tools and libraries:

- A C++20 compiler and GNU Make.
- `pkg-config` and `wayland-scanner`.
- wlroots 0.20 development headers and library (`wlroots-0.20.pc`).
- Wayland server and wayland-protocols development files.
- xkbcommon development files.
- wlroots' transitive dependencies, including pixman and libdrm headers.

On Fedora, install the principal packages with:

```sh
sudo dnf install gcc-c++ make pkgconf-pkg-config wlroots-devel wayland-devel wayland-protocols-devel libxkbcommon-devel
```

`foot` is the default terminal. Install it or select another terminal with `--terminal`. Fuzzel and Waybar are the default launcher and status bar. On Fedora, install all three runtime applications with `sudo dnf install foot fuzzel waybar`. Set `status_bar =` to an empty value to disable automatic bar startup.

## Build and install

```sh
make -j"$(nproc)"
make check
```

The executable is `build/gcwm`. The Makefile generates the layer-shell server protocol header from `protocols/wlr-layer-shell-unstable-v1.xml`, tracks header dependencies, and supports the customary `CXX`, `CXXFLAGS`, `CPPFLAGS`, `LDFLAGS`, `LDLIBS`, `PKG_CONFIG`, `WAYLAND_SCANNER`, and `WLROOTS_PKG` overrides.

Install under `/usr/local` by default:

```sh
sudo make install
```

Select another installation prefix or staging directory:

```sh
make install PREFIX="$HOME/.local"
make install DESTDIR=/tmp/gcwm-package
```

Remove build products with `make clean` and remove the installed executables with `make uninstall`.

## Run

For a normal session from a TTY, use the launcher from the source tree or after installation:

```sh
./start-gcwm
# or, after make install:
start-gcwm
```

The launcher requires `XDG_RUNTIME_DIR`, sets `XDG_CURRENT_DESKTOP=gcwm`, `XDG_SESSION_DESKTOP=gcwm`, and `XDG_SESSION_TYPE=wayland`, and forwards all arguments to `gcwm`. It defaults `WLR_BACKENDS` to `drm` so startup remains direct even when `DISPLAY` or `WAYLAND_DISPLAY` is inherited; `--nested` selects the host backend instead, and an explicitly set `WLR_BACKENDS` takes precedence. It loads optional environment customizations from `/etc/gcwm/environment` and `${XDG_CONFIG_HOME:-~/.config}/gcwm/environment`, applies wlroots virtual-machine compatibility settings, and sends output to the journal when `systemd-cat` is available. Set `GCWM_COMMAND` to select a different compositor executable.

Run direct mode from a free text TTY after logging in there; an active graphical session retains control of its DRM and input devices. For example, pass a specific configuration with `start-gcwm --config ~/.config/gcwm/config`. To launch inside an existing desktop instead, use `start-gcwm --nested` or invoke the compositor directly as below.

To run GCWM as a window inside an existing Wayland or X11 desktop, use nested mode:

```sh
./build/gcwm --nested --startup foot
```

Nested mode selects the Wayland backend when `WAYLAND_DISPLAY` is set, otherwise the X11 backend when `DISPLAY` is set. It exits with a clear error when neither host session variable is available. Without `--nested`, wlroots normally selects a nested backend automatically in a graphical session:

```sh
./build/gcwm --startup foot
```

From a TTY, run without `--nested` and without an active `DISPLAY` or `WAYLAND_DISPLAY` to use the DRM/libinput backend. Log out of other graphical sessions on that TTY first. Session and device access must be available through the system's seat manager.

For a headless smoke session:

```sh
WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1 \
    ./build/gcwm --startup foot
```

Command-line forms:

```text
gcwm [-n] [-c CONFIG] [-s STARTUP_COMMAND] [-t TERMINAL]
gcwm --msg COMMAND [--socket PATH]
gcwm --help | --version
```

`--nested` (`-n`) explicitly selects a host Wayland or X11 backend. `--startup` runs a command through `/bin/sh -c` after the backend starts. `--config` loads a specific configuration file. `--terminal` overrides the configured terminal command.

## Configuration

GCWM reads `$XDG_CONFIG_HOME/gcwm/config`, falling back to `~/.config/gcwm/config`. A missing default file uses built-in defaults. To start with the supplied example:

```sh
install -Dm644 config/gcwm.conf.example ~/.config/gcwm/config
```

Restart GCWM after editing the file. Settings include `terminal`, `launcher`, `status_bar`, `background_color`, `accent_color`, `inactive_border_color`, `border_width`, `gaps`, `master_ratio`, and the `hotkey_*` entries shown in the example. The launcher defaults to `fuzzel`; the bar defaults to `waybar` and starts with the compositor. An empty `status_bar` disables it. Colors accept `#RRGGBB` or `#RRGGBBAA`. Hotkeys combine Alt, Shift, Ctrl, or Super with an XKB key name, such as `Super+Return` or `Alt+Shift+q`.

Install the matching Waybar and Fuzzel themes with:

```sh
mkdir -p ~/.config/waybar ~/.config/fuzzel
cp config/waybar.jsonc ~/.config/waybar/config
cp config/waybar.css ~/.config/waybar/style.css
cp config/fuzzel.ini ~/.config/fuzzel/fuzzel.ini
```

The supplied Waybar shows an application-launcher button, clock, CPU, memory, audio, network, battery, and system tray. The `Apps` button opens Fuzzel.

## Keybindings

| Binding | Action |
| --- | --- |
| Alt+Return | Launch the configured terminal |
| Alt+Ctrl+Return | Open the Fuzzel application launcher |
| Alt+J | Focus the next window on the current output |
| Alt+K | Focus the previous window on the current output |
| Alt+Left / Alt+Right | Focus the nearest window in that horizontal direction |
| Alt+Up / Alt+Down | Focus the nearest window in that vertical direction |
| Alt+H | Shrink the master area by 5% |
| Alt+L | Grow the master area by 5% |
| Alt+Shift+K / Alt+Shift+J | Swap the focused tiled window with the previous / next tiled window |
| Alt+Ctrl+K / Alt+Ctrl+J | Shrink / grow a right-column window's height, or a floating window's height by 50 px |
| Alt+Ctrl+H / Alt+Ctrl+L | Shrink / grow a floating window's width by 50 px |
| Alt+Space | Promote the focused window to master |
| Alt+Shift+Space | Toggle floating for the focused window |
| Alt+1 … Alt+9 | Switch the current output to workspace 1–9 |
| Alt+Shift+1 … Alt+Shift+9 | Move the focused window to workspace 1–9 without following it |
| Alt+F | Toggle fullscreen for the focused window |
| Alt+Shift+Q | Ask the focused application to close |
| Alt+Shift+E | Exit GCWM |
| Alt+Left mouse drag | Float and move the dragged window |
| Alt+Right mouse drag | Resize a floating window from its nearest corner, or resize a right-column window's height |

A normal Alt+Q keypress is sent to the application. Directional focus uses window positions across the full output layout, so it works between master and stack windows, floating windows, and adjacent outputs. Clicking a window focuses it. Stack-height bindings affect only right-column windows when at least two are present; width bindings affect only floating windows. Keyboard layout selection uses xkbcommon's defaults and honors the standard XKB environment variables.

## IPC

The server creates a user-only Unix datagram socket at:

```text
$XDG_RUNTIME_DIR/gcwm-$WAYLAND_DISPLAY.sock
```

Set `GCWM_SOCKET` to override this path on both server and client, or pass `--socket` to either mode. A client invocation without `--socket` uses `GCWM_SOCKET` first and then constructs the default path.

Examples:

```sh
./build/gcwm --msg status
./build/gcwm --msg focus-next
./build/gcwm --msg focus-left
./build/gcwm --msg "workspace 2"
./build/gcwm --msg "move-to-workspace 3"
./build/gcwm --msg promote
./build/gcwm --msg swap-next
./build/gcwm --msg stack-increase
./build/gcwm --msg master-decrease
./build/gcwm --msg float
./build/gcwm --msg "resize 1280 720"
./build/gcwm --msg "resize-by 50 -50"
./build/gcwm --msg tile
./build/gcwm --msg launcher
./build/gcwm --msg fullscreen
./build/gcwm --msg close
```

Available commands:

| Command | Effect |
| --- | --- |
| `status` | Return output count, mapped window count across all workspaces, active workspace, and focused title |
| `workspace NUMBER` | Switch the focused or pointer output to workspace 1–9 |
| `move-to-workspace NUMBER` | Move the focused window to workspace 1–9 without following it |
| `resize WIDTH HEIGHT` | Float the focused window, center it, and set its size (1–16384 pixels per dimension) |
| `resize-by DELTA_WIDTH DELTA_HEIGHT` | Float the focused window if needed and adjust both dimensions by signed deltas (-16384–16384), clamping the result to valid dimensions |
| `float` | Toggle floating; entering floating mode preserves the current size and position |
| `tile` | Return the focused floating window to the tiling layout |
| `swap-next`, `swap-prev` | Swap with the adjacent tiled window on the same output, including master/stack swaps |
| `stack-increase`, `stack-decrease` | Adjust the focused right-column window's height weight by 0.1; requires at least two stack windows |
| `launcher` | Open the configured application launcher |
| `focus-next` | Focus the next window |
| `focus-prev` | Focus the previous window |
| `focus-left`, `focus-right`, `focus-up`, `focus-down` | Focus the nearest window in the requested direction |
| `promote` | Make the focused window master |
| `close` | Request closure of the focused window |
| `fullscreen` | Toggle focused-window fullscreen |
| `master-increase` | Grow the master area by 5% |
| `master-decrease` | Shrink the master area by 5% |
| `quit` | Terminate the compositor |
| `help` | List command names |

Responses begin with `ok` or `error`. Client mode prints the response, returns nonzero for an error response, and times out after two seconds without a reply.

## Go HTTP services

Build and run the service from the same graphical session as GCWM so it inherits `XDG_RUNTIME_DIR` and `WAYLAND_DISPLAY`:

```sh
cd src/services
go build -o ../../build/gcwm-services ./cmd/gcwm-services
cd ../..
./build/gcwm-services
```

It listens on `127.0.0.1:8765`. Override this with `-addr` or `GCWM_SERVICE_ADDR`, and override the compositor socket with `-socket` or `GCWM_SOCKET`. When the service runs from the host shell beside a nested GCWM, pass the nested compositor's reported socket explicitly. See [the complete Go services manual](docs/SERVICES.md) for configuration, IPC behavior, every request and response schema, error statuses, package APIs, and operational examples.

| Endpoint | Request |
| --- | --- |
| `GET /healthz` | Service health |
| `GET /v1/compositor/status` | Compositor output/window/workspace status |
| `POST /v1/workspaces/switch` | `{"workspace":2}`; switches the focused or pointer output |
| `POST /v1/windows/workspace` | `{"workspace":2}`; moves the focused window without following it |
| `POST /v1/windows/resize` | `{"width":1280,"height":720}`; floats, centers, and resizes the focused window |
| `POST /v1/windows/resize-by` | `{"delta_width":50,"delta_height":-50}`; floats if needed and relatively resizes the focused window |
| `POST /v1/windows/float` | Toggles floating for the focused window |
| `POST /v1/windows/tile` | Returns the focused window to tiling |
| `POST /v1/windows/swap` | `{"direction":"next"}`; also accepts `previous` |
| `POST /v1/windows/stack/resize` | `{"direction":"increase"}`; also accepts `decrease` |
| `POST /v1/apps` | `{"command":"foot","args":[]}`; starts an executable without a shell |
| `GET /v1/system` | CPU utilization, logical cores, memory, load averages, hostname, and uptime |
| `POST /v1/power` | `{"action":"suspend"}`; also supports `hibernate`, `reboot`, and `poweroff` through `systemctl` |

For example:

```sh
curl -s http://127.0.0.1:8765/v1/system
curl -s -X POST http://127.0.0.1:8765/v1/windows/resize \
    -H 'Content-Type: application/json' -d '{"width":1280,"height":720}'
curl -s -X POST http://127.0.0.1:8765/v1/apps \
    -H 'Content-Type: application/json' -d '{"command":"foot"}'
```

Power actions require the session's existing `systemctl` authorization. Keep the HTTP listener on localhost unless access is controlled separately.

## Layout behavior

GCWM provides workspaces 1–9. Each output independently selects its visible workspace, and every window retains its workspace, floating geometry, and stack-height weight. New windows join the pointer output's active workspace. Switching workspaces hides the previous workspace's windows, focuses the first visible window when available, and exits fullscreen on that output. Moving the focused window to another workspace does not follow it; focus remains with a visible window on the source workspace. After output removal, windows retain their workspace on the replacement output.

The first window in a workspace is the master. Later windows appear in the vertical stack in creation order. Promotion swaps the focused window with the master without changing the other stack entries. Adjacent swaps reorder any two neighboring tiled windows on an output and do not wrap at either end. Stack heights are distributed according to per-window weights, initially equal; adjustment changes the focused stack window's weight within 0.2–5.0 and compensates through the other stack heights. Closing or unmapping a window immediately recomputes all output layouts.

GCWM advertises the xdg-decoration protocol and selects server-side mode for every toplevel decoration object. Protocol-aware clients omit their client-side titlebars and use GCWM's borders.

Each tiled cell includes the configured border: the compositor subtracts border thickness from the xdg content size and positions content inside the cell. This keeps decorations within output bounds and preserves the configured visual gaps. Border positions and sizes follow each client's committed xdg window geometry. The scene node uses the geometry origin supplied by wlroots directly, so clients with non-zero geometry offsets, including Chromium, keep their content and borders aligned with the assigned cell.

`float` or Alt+Shift+Space toggles floating while preserving the current content size and position. `resize WIDTH HEIGHT` floats and centers the window once, with dimensions excluding borders; `resize-by DELTA_WIDTH DELTA_HEIGHT` adjusts an existing size and floats a tiled window without recentering it. Width and height changes preserve the floating position across subsequent layout changes. Tiled windows continue to use the remaining layout, and `tile` returns the window to tiling.

An xdg-shell client's interactive move or resize request also makes its window floating. Moving follows the pointer until button release. Resizing honors the requested top, bottom, left, and right edges, including diagonal corners, and keeps opposite edges anchored. Dimensions are clamped to 1–16384 content pixels.

Alt+Left mouse drag floats and moves any dragged toplevel. Alt+Right mouse drag resizes a floating window from the corner nearest the pointer. On a right-column tiled window, vertical Alt+Right dragging instead adjusts that window's stack-height weight while the other stack windows compensate. These compositor shortcuts consume their mouse press and release events.

Layer-shell surfaces are arranged in background, bottom, top, and overlay layers. Positive exclusive zones shrink the usable output area before master-and-stack cells are computed, so the default Waybar does not cover tiled windows. Layer-shell popups and exclusive keyboard focus for launchers are supported. Fullscreen hides non-overlay layer surfaces on its output.

Fullscreen applies to one window at a time. The fullscreen window fills the output without GCWM borders, and other windows on that output are hidden until fullscreen ends. Maximize and minimize requests receive protocol-compliant configure replies while the current layout remains authoritative.

The current shell scope is xdg-shell and wlr-layer-shell. Xwayland is outside this version's scope.

## Source and API documentation

- `src/compositor/main.cpp`: command-line parsing, configuration loading, and process entry.
- `src/compositor/config.hpp` / `config.cpp`: defaults and configuration-file parsing.
- `src/compositor/server.hpp` / `server.cpp`: compositor state, event dispatch, focus, decorations, floating windows, layer-shell surfaces, and tiling.
- `protocols/wlr-layer-shell-unstable-v1.xml`: upstream layer-shell protocol used to generate the server header.
- `config/waybar.jsonc`, `config/waybar.css`, `config/fuzzel.ini`: matching status-bar and launcher configuration.
- `src/compositor/ipc.hpp` / `ipc.cpp`: Unix datagram server and client.
- `src/services`: Go HTTP services and compositor IPC client.
- `src/compositor/wlroots.hpp`: C/C++ compatibility and unified wlroots includes.
- `docs/API.md`: description of every authored function, struct, class, member, and internal constant.
- `docs/SERVICES.md`: complete Go service operations, HTTP API, and package reference.

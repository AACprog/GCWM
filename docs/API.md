# GCWM API reference

This document covers every function, struct, class, data member, type alias, and internal constant authored for GCWM. wlroots, Wayland, xkbcommon, and standard-library entities are external dependencies and are not re-documented here.

All compositor entities are in `namespace gcwm`, except `main` and the file-local `print_usage` helper. Public headers use C++ types while wlroots listeners remain C-compatible callback entry points.

## Ownership and threading

`Server` owns outputs, keyboards, toplevels, popups, and layer surfaces through `std::unique_ptr`. Object addresses remain stable when the owning vectors reorder or grow. Raw wlroots pointers are borrowed and remain valid for the corresponding wlroots lifetime. `focused_`, `focused_layer_`, `fullscreen_`, and `grabbed_` are non-owning pointers cleared on unmap, output removal, grab completion, or destruction as appropriate.

Wayland, wlroots, and IPC callbacks execute on the compositor's single Wayland event-loop thread. No entity is thread-safe for concurrent external access. IPC commands are serialized by that event loop.

## `src/compositor/main.cpp`

### `void print_usage(const char* program)`

A file-local helper that prints both invocation forms and all command-line options to standard output, including explicit nested mode. `program` is the executable name used in the examples, normally `argv[0]`.

### `int main(int argc, char** argv)`

Parses short and long options with `getopt_long`, rejects positional arguments and incompatible option combinations, and selects server or IPC-client mode. Client mode resolves the socket, sends one command, prints its reply, and returns `1` for an `error` reply. In server mode, `--nested`/`-n` requires a nonempty host `WAYLAND_DISPLAY` or `DISPLAY`, preferring Wayland and setting `WLR_BACKENDS` to `wayland` or `x11` accordingly. Server mode applies an optional IPC path, loads the default or explicit config file, applies the terminal override, initializes logging, constructs `gcwm::Server`, starts it, and runs the Wayland event loop. Returns `0` on success, `2` for invalid arguments, or `1` for nested-session, initialization, IPC, or runtime setup failures. Exceptions are reported as `gcwm: <message>`.

## `src/compositor/config.hpp` and `config.cpp`

### Configuration types

`workspace_count` is the global numbered-workspace limit, `9`. `Color` stores straight floating-point `red`, `green`, `blue`, and `alpha` channels accepted by wlroots scene rectangles. `Hotkey` stores a `modifiers` bitmask and an xkbcommon `symbol`. `Hotkeys` contains `terminal`, `launcher`, `close`, `quit`, `focus_next`, `focus_previous`, `focus_left`, `focus_right`, `focus_up`, `focus_down`, `master_decrease`, `master_increase`, `swap_previous`, `swap_next`, `height_decrease`, `height_increase`, `width_decrease`, `width_increase`, `promote`, `floating`, and `fullscreen` bindings. Its `workspaces` and `move_to_workspace` arrays each contain nine numbered bindings.

`Config` contains the `terminal`, `launcher`, and `status_bar` shell commands, `background`, `accent`, and `inactive_border` colors, integer `gaps` and `border_width`, floating-point `master_ratio`, and the `hotkeys` group.

#### `Config::Config()`

Installs the built-in `foot` terminal, `fuzzel` launcher, `waybar` status bar, palette, eight-pixel gaps, two-pixel borders, master ratio `0.55`, and the default keybindings documented in the README, including Alt+Ctrl+Return for the launcher, Alt+1–9 for workspace switching, and Alt+Shift+1–9 for moving windows.

### `std::filesystem::path default_config_path()`

Returns `$XDG_CONFIG_HOME/gcwm/config`, or `$HOME/.config/gcwm/config` when `XDG_CONFIG_HOME` is absent. Throws when neither environment variable is available.

### `Config load_config(const std::filesystem::path& path)`

Loads `key = value` entries, ignores blank lines and lines beginning with `#` or `;`, applies overrides to a default `Config`, validates ranges and duplicate hotkeys, and returns the result. Terminal and launcher commands must be nonempty; an empty status-bar command is accepted and disables automatic startup. Errors include the path and current line number.

File-local helpers perform whitespace and case normalization (`trim`, `lowercase`), parse colors (`parse_color`), bounded integers (`parse_integer`), master ratios (`parse_ratio`), and modifier/keysym combinations (`parse_hotkey`). `hotkey_for_key` selects a binding by setting name, and `validate_unique_hotkeys` rejects duplicate action bindings.

## `src/compositor/ipc.hpp` and `ipc.cpp`

### `using CommandHandler`

`std::function<std::string(std::string_view)>`, the callback type used to turn a received IPC command into its response. The server invokes it synchronously on the Wayland event-loop thread.

### `class IpcServer`

Owns one nonblocking Unix datagram socket, its filesystem path, its Wayland event-loop registration, and the command callback. It accepts one datagram per event-loop dispatch and sends a datagram response to the peer address.

#### Members

| Member | Description |
| --- | --- |
| `int fd_` | Socket file descriptor, or `-1` when stopped. |
| `wl_event_source* event_source_` | Borrowed Wayland event-loop registration; removed before socket closure. |
| `std::filesystem::path socket_path_` | Bound filesystem socket path; empty while stopped. |
| `CommandHandler handler_` | Callback that executes commands and creates replies. |

#### `IpcServer()`

Value-initializes the server in stopped state. It performs no filesystem or event-loop operations.

#### `~IpcServer()`

Calls `stop()` to unregister the event source, close the descriptor, and unlink the socket.

#### `bool start(wl_display& display, CommandHandler handler)`

Resolves `default_ipc_socket_path()`, validates its length, and replaces an existing filesystem entry only when it is a socket. Creates a nonblocking, close-on-exec Unix datagram socket, binds it, changes its permissions to `0600`, and registers it with `display`'s event loop. Stores the command handler. Returns `true` on success or when already started; returns `false` and cleans up on invalid input, unsafe paths, system-call failure, or registration failure.

#### `void stop()`

Removes the event source if registered, closes the descriptor if open, unlinks the bound path if present, and clears the handler. Safe to call repeatedly and during partial initialization.

#### `static int handle_event(int fd, std::uint32_t mask, void* data)`

Private Wayland file-descriptor callback. `data` points to the `IpcServer`. For a readable event, receives at most 4096 bytes, invokes `handler_`, converts exceptions into `error` responses, ensures a trailing newline, and sends the response to the datagram peer. Transient receive errors are ignored; other receive errors are logged. Always returns `0`, as expected by the event loop.

### `std::filesystem::path default_ipc_socket_path()`

Returns `GCWM_SOCKET` when it is nonempty. Otherwise constructs `$XDG_RUNTIME_DIR/gcwm-$WAYLAND_DISPLAY.sock`. Throws `std::runtime_error` when a required environment variable is absent or empty.

### `std::string send_ipc_command(std::string_view command, const std::filesystem::path& socket_path)`

Sends one command from a close-on-exec Unix datagram socket. Uses Linux's abbreviated-bind autobind feature to allocate a unique abstract peer address, waits up to two seconds with `poll`, and receives at most 16384 response bytes. Validates nonempty commands and path length. Closes the descriptor on every exit path. Returns the complete response. Throws `std::invalid_argument`, `std::runtime_error`, or `std::system_error` on validation failures, timeout, or operating-system errors.

## `src/compositor/server.hpp` and `server.cpp`

### Internal constants

| Constant | Description |
| --- | --- |
| `constexpr double minimum_master_ratio = 0.2` | Smallest permitted master-area fraction. |
| `constexpr double maximum_master_ratio = 0.8` | Largest permitted master-area fraction. |
| `constexpr double minimum_stack_weight = 0.2` | Smallest relative height weight for a stack window. |
| `constexpr double maximum_stack_weight = 5.0` | Largest relative height weight for a stack window. |
| `constexpr double stack_resize_step = 0.1` | Weight change made by one stack-height command or keypress. |
| `constexpr int floating_resize_step = 50` | Content-pixel change made by one relative-resize keypress. |
| `constexpr int minimum_window_size = 1` | Smallest accepted floating or interactive content dimension. |
| `constexpr int maximum_window_size = 16384` | Largest accepted floating, interactive, or relative-resize content dimension and delta magnitude. |

### `struct Output`

Associates a wlroots output with its scene objects, input-event listeners, and persistent tiling configuration.

#### Members

| Member | Description |
| --- | --- |
| `Server& server` | Owning compositor. |
| `wlr_output* output` | Borrowed wlroots output. |
| `wlr_scene_output* scene_output` | Scene viewport used for frame rendering. |
| `wlr_scene_rect* background` | Owned scene rectangle sized and positioned with the output. |
| `double master_ratio` | Master width fraction for this output, initialized from `Config`. |
| `int workspace` | Independently selected visible workspace, numbered 1–9 and initially `1`. |
| `wl_listener frame` | Registration for frame-ready events. |
| `wl_listener request_state` | Registration for backend output-state requests. |
| `wl_listener destroy` | Registration for output destruction. |

#### `Output(Server& server, wlr_output& output)`

Stores the compositor and wlroots output references and value-initializes the remaining state.

#### `~Output()`

Disconnects all three listeners and destroys the background scene node. The wlroots output itself is owned by the backend.

### `struct Keyboard`

Associates a wlroots keyboard with its owner and event registrations.

#### Members

| Member | Description |
| --- | --- |
| `Server& server` | Owning compositor. |
| `wlr_keyboard* keyboard` | Borrowed wlroots keyboard. |
| `wl_listener modifiers` | Registration for modifier-state changes. |
| `wl_listener key` | Registration for key press and release events. |
| `wl_listener destroy` | Registration for device destruction. |

#### `Keyboard(Server& server, wlr_keyboard& keyboard)`

Stores the compositor and keyboard references and value-initializes listeners.

#### `~Keyboard()`

Disconnects modifier, key, and destroy listeners. It does not destroy the backend-owned keyboard.

### `struct Toplevel`

Tracks an xdg-toplevel through creation, mapping, tiling, fullscreen, unmapping, and destruction.

#### Members

| Member | Description |
| --- | --- |
| `Server& server` | Owning compositor. |
| `wlr_xdg_toplevel* toplevel` | Borrowed wlroots xdg-toplevel. |
| `wlr_xdg_toplevel_decoration_v1* decoration` | Borrowed decoration object, or `nullptr`; cleared by its destroy listener. |
| `wlr_scene_tree* scene_tree` | Scene subtree containing the window and its descendants. |
| `Output* output` | Non-owning assigned output, or `nullptr` before mapping or without outputs. |
| `int workspace` | Persistent numbered workspace; `0` before initial assignment, then 1–9. |
| `bool mapped` | Whether the client has a visible mapped buffer. |
| `bool fullscreen` | Whether GCWM has placed this window in fullscreen state. |
| `bool floating` | Whether this window uses explicit sizing instead of tiling. |
| `int floating_width`, `int floating_height` | Requested floating content dimensions. |
| `int floating_x`, `int floating_y` | Persistent output-layout coordinates of floating content. |
| `bool floating_positioned` | Whether floating coordinates are fixed; explicit absolute resizing clears this to request one centered placement. |
| `double stack_weight` | Relative height weight used while this window belongs to a right-column stack; initially `1.0`. |
| `int layout_x`, `int layout_y` | Intended output-layout coordinates of the xdg content geometry. |
| `bool positioned` | Whether the layout coordinates have been assigned. |
| `std::array<wlr_scene_rect*, 4> borders` | Top, bottom, left, and right decoration rectangles owned by the scene subtree. |
| `wl_listener map` | Registration for surface mapping. |
| `wl_listener unmap` | Registration for surface unmapping. |
| `wl_listener commit` | Registration for surface commits and initial configuration. |
| `wl_listener destroy` | Registration for toplevel destruction. |
| `wl_listener decoration_request_mode` | Registration that reasserts server-side decorations after client mode requests. |
| `wl_listener decoration_destroy` | Registration that disconnects decoration listeners and clears `decoration`. |
| `wl_listener request_move` | Registration for client move requests. |
| `wl_listener request_resize` | Registration for client resize requests. |
| `wl_listener request_maximize` | Registration for maximize requests. |
| `wl_listener request_fullscreen` | Registration for fullscreen requests. |
| `wl_listener request_minimize` | Registration for minimize requests. |

#### `Toplevel(Server& server, wlr_xdg_toplevel& toplevel)`

Stores owner and wlroots pointers; initializes the window as unmapped, tiled, non-fullscreen, and unassigned to an output.

#### `~Toplevel()`

Disconnects every listener registered by this object. Scene-tree destruction is handled by the scene root.

### `struct Popup`

Tracks an xdg-popup and its commit and destroy listeners.

#### Members

| Member | Description |
| --- | --- |
| `Server& server` | Owning compositor. |
| `wlr_xdg_popup* popup` | Borrowed wlroots popup. |
| `wl_listener commit` | Registration for popup surface commits. |
| `wl_listener destroy` | Registration for popup destruction. |

#### `Popup(Server& server, wlr_xdg_popup& popup)`

Stores the owner and wlroots popup and value-initializes listeners.

#### `~Popup()`

Disconnects both listeners. The scene and wlroots popup are destroyed through their respective owners.

### `struct LayerSurface`

Tracks a wlr-layer-shell surface, its scene helper, assigned output, mapping state, and listeners.

#### Members

| Member | Description |
| --- | --- |
| `Server& server` | Owning compositor. |
| `wlr_layer_surface_v1* layer_surface` | Borrowed wlroots layer surface. |
| `wlr_scene_layer_surface_v1* scene_layer_surface` | Borrowed scene helper that positions and configures the surface. |
| `Output* output` | Non-owning assigned output. |
| `bool mapped` | Whether the layer surface has a visible committed buffer. |
| `wl_listener map`, `unmap` | Surface mapping-state registrations. |
| `wl_listener commit` | Surface commit registration used to recompute layer and window layouts. |
| `wl_listener destroy` | Layer-surface destruction registration. |

#### `LayerSurface(Server& server, wlr_layer_surface_v1& layer_surface)`

Stores the owner and borrowed wlroots pointer and value-initializes the remaining state.

#### `~LayerSurface()`

Disconnects all four listeners. Scene and wlroots object destruction remains with their respective owners.

### `class Server`

Central compositor object. It creates Wayland globals and wlroots resources, owns all managed entities, dispatches events, implements per-output workspaces, focus, fullscreen, and interactive floating grabs, computes weighted master-and-stack layouts, launches processes, and executes IPC commands.

#### Public functions

##### `Server()`

Creates an uninitialized server with null resource pointers, empty ownership vectors, no focused or fullscreen window, and default `Config`. Call `initialize()` before `start()`.

##### `~Server()`

Calls `shutdown()` and releases remaining compositor resources.

##### `bool initialize()`

Creates the Wayland display, automatic backend, renderer, allocator, compositor/subcompositor/data-device globals, output layout, scene layers, xdg-shell, layer-shell, xdg-decoration manager, xdg-output manager, cursor, cursor theme, and seat. Registers all global input, output, cursor, seat, xdg-shell, and layer-shell listeners. Returns `false` after logging when a required resource cannot be created. Partial state is safely reclaimed by the destructor.

##### `bool start(std::string_view startup_command = {})`

Creates an automatic Wayland socket, exports `WAYLAND_DISPLAY`, starts IPC, and starts the backend. Logs the selected display, launches the configured status bar when nonempty, optionally launches `startup_command`, and performs the initial layout. Returns `false` if prerequisite initialization, socket setup, environment setup, IPC setup, or backend startup fails.

##### `void run()`

Runs the Wayland event loop until `wl_display_terminate` is called. Does nothing when no display exists.

##### `void set_config(Config config)`

Move-assigns the complete compositor configuration before backend startup.

##### `void set_terminal(std::string terminal)`

Overrides the configured terminal command when `terminal` is nonempty. Empty input leaves the current command intact.

##### `std::string execute_command(std::string_view command)`

Trims leading horizontal whitespace and trailing horizontal whitespace, carriage returns, and newlines. Executes one of the documented IPC commands and returns an `ok` or `error` response. `status` reports outputs, mapped windows across all workspaces, active workspace, and the focused title with embedded newlines replaced by spaces. `workspace NUMBER` and `move-to-workspace NUMBER` validate 1–9 and switch the selected output or move focus without following it. `resize WIDTH HEIGHT` validates dimensions, floats, and centers the focused window; `resize-by DELTA_WIDTH DELTA_HEIGHT` validates signed deltas and applies a clamped relative floating resize. `float` toggles floating, while `tile` forces tiling. `swap-next`/`swap-prev` reorder adjacent tiled windows, and `stack-increase`/`stack-decrease` adjust a focused stack window's weight. `launcher` starts the configured launcher. Directional `focus-*` commands use the same spatial selection as arrow-key bindings. `help` returns all supported command names, including `help` itself. `quit` terminates the event loop.

#### Private lifecycle and listener functions

##### `void shutdown()`

Ends any pointer grab, stops IPC, disconnects global listeners, destroys Wayland clients, clears managed toplevel, popup, and layer-surface objects, destroys the scene root, and releases cursor, allocator, renderer, backend, and display resources. Null checks and idempotent listener removal allow normal and partial-initialization cleanup.

##### `void add_listener(wl_listener& listener, wl_signal& signal, wl_notify_func_t callback)`

Sets `listener.notify` to `callback` and appends the listener to `signal`.

##### `void remove_listener(wl_listener& listener)`

Removes a listener when both intrusive-list links are nonnull, then zeroes its link. A zeroed listener can safely be passed again.

#### Private output and input functions

##### `void on_new_output(wlr_output& output)`

Initializes rendering, enables the output at its preferred mode when available, creates its `Output` wrapper and listeners, adds a background and scene output, auto-places it in the output layout, refreshes geometry, and recomputes tiling.

##### `void on_output_destroy(Output& output)`

Finds the wrapper, selects a remaining output as replacement, exits fullscreen on the removed output, and reassigns affected windows while preserving their workspaces. Ends a grab involving a reassigned window, clears focus if the focused window's workspace is inactive on the replacement, destroys orphaned layer surfaces when no output remains, erases the wrapper, and retiles. It focuses a remaining visible window if no focus remains.

##### `void refresh_output(Output& output)`

Queries the output's logical layout box, falls back to its effective resolution when needed, and synchronizes the background rectangle's position and dimensions.

##### `void on_new_input(wlr_input_device& device)`

Configures keyboards through `add_keyboard`, attaches pointer devices to the shared cursor, ignores unsupported device categories, and refreshes seat capabilities.

##### `void add_keyboard(wlr_input_device& device)`

Creates and installs the default xkbcommon keymap, sets repeat to 25 Hz after 600 ms, creates a `Keyboard`, connects its listeners, assigns it to the seat, and transfers ownership to `keyboards_`. Logs and returns on keymap setup failure.

##### `void update_seat_capabilities()`

Always advertises pointer capability and advertises keyboard capability only while at least one managed keyboard exists.

##### `bool handle_keybinding(Keyboard& keyboard, xkb_keysym_t symbol, std::uint32_t modifiers)`

Masks lock modifiers, normalizes keysym case so shifted letter bindings match, compares the resulting modifiers and keysym against configured bindings, and dispatches process launch, focus movement, workspace switching or focused-window transfer, master resizing, adjacent swaps, contextual stack/floating height resizing, floating width resizing, floating toggle, promotion, fullscreen, close, or exit. Returns `true` when the key must be consumed and `false` when it should be forwarded to the client.

##### `void process_cursor_motion(std::uint32_t time_msec)`

During an interactive grab, applies cursor motion to the grabbed floating window without sending ordinary pointer motion. Otherwise finds the surface under the layout-space cursor, restores the default cursor over empty space, and emits pointer enter/motion or clears pointer focus. `time_msec` is forwarded to Wayland clients in passthrough mode.

##### `Toplevel* toplevel_at(double layout_x, double layout_y, wlr_surface** surface, double* surface_x, double* surface_y)`

Hit-tests the scene at output-layout coordinates. On a surface-buffer hit, returns the nearest ancestor whose `node.data` identifies a `Toplevel`, writes the wlroots surface and surface-local coordinates, and returns that toplevel. Returns `nullptr` for empty space or non-surface nodes.

#### Private shell functions

##### `void on_new_toplevel(wlr_xdg_toplevel& toplevel)`

Creates a disabled scene subtree, four border rectangles, and `Toplevel` wrapper, links scene/user data, registers all surface and request listeners, and takes ownership. Initial configure state is deferred until the initial commit.

##### `void set_server_decoration(Toplevel& toplevel)`

Requests `WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE` when a decoration object exists and its xdg surface is initialized. Deferring uninitialized objects avoids scheduling an xdg configure before the initial commit. Initial commits and subsequent client mode requests call this helper.

##### `void on_toplevel_map(Toplevel& toplevel)`

Marks the window mapped, assigns the output under the cursor, initializes an unassigned workspace from that output's active workspace, focuses visible windows when no fullscreen window is active, and retiles all outputs. A previously assigned workspace survives remapping.

##### `void on_toplevel_unmap(Toplevel& toplevel)`

Ends its active pointer grab, marks and hides the window, clears fullscreen state, transfers or clears keyboard focus, and retiles all outputs.

##### `void on_toplevel_destroy(Toplevel& toplevel)`

Ends its active pointer grab, clears fullscreen/focus references, erases the wrapper, chooses another window on its output when necessary, and retiles all outputs.

##### `void on_new_popup(wlr_xdg_popup& popup)`

Resolves the parent xdg-surface or layer-surface scene tree, creates the popup subtree, records it in `base->data`, registers commit/destroy listeners, and takes ownership. Invalid parents are rejected and the popup is dismissed.

##### `void on_popup_destroy(Popup& popup)`

Finds and erases the popup wrapper, disconnecting its listeners through the destructor.

##### `void on_new_layer_surface(wlr_layer_surface_v1& layer_surface)`

Assigns the requested or pointer output, creates a scene layer-surface helper in the pending layer's tree, registers map/unmap/commit/destroy listeners, and takes ownership. Surfaces that cannot be assigned or added to the scene are destroyed.

##### `void on_layer_surface_map(LayerSurface& layer_surface)`

Marks and shows the layer surface, recomputes all layouts, and gives exclusive keyboard focus to surfaces requesting exclusive keyboard interactivity.

##### `void on_layer_surface_unmap(LayerSurface& layer_surface)`

Marks and hides the layer surface, releases exclusive layer keyboard focus and restores the focused toplevel when necessary, and recomputes usable areas and layouts.

##### `void on_layer_surface_destroy(LayerSurface& layer_surface)`

Clears exclusive layer focus, restores toplevel keyboard focus when necessary, erases the wrapper, and recomputes all layouts.

#### Private focus and layout functions

`FocusDirection` selects `left`, `right`, `up`, or `down` spatial focus. `CursorMode` selects `passthrough`, floating `move`, floating `resize`, or right-column `stack_resize` pointer behavior.

##### `Output* output_at_cursor()`

Returns the managed output containing the cursor in layout coordinates. Falls back to the first output, then `nullptr` when no outputs exist.

##### `Output* output_for_focus()`

Returns the focused window's output when available, otherwise `output_at_cursor()`.

##### `std::vector<Toplevel*> mapped_windows(Output* output) const`

Returns non-owning pointers to mapped windows assigned to `output` and its active workspace, preserving `toplevels_` order and therefore master/stack order. A null output returns an empty vector.

##### `void focus_toplevel(Toplevel* toplevel)`

Releases exclusive layer-surface keyboard focus when needed, deactivates the previous window, updates `focused_`, refreshes old and new border colors, raises and activates the new mapped window, and sends keyboard enter with the active keymap. A null argument clears keyboard focus. Unmapped, unassigned, inactive-workspace targets and redundant focus changes are ignored.

##### `void focus_next(int direction)`

Cycles focus within the focused or pointer output using `direction` (`1` or `-1`). Wraps at either end, selects the first window if current focus is absent, clears focus when empty, and does nothing during fullscreen or for zero direction.

##### `void focus_direction(FocusDirection direction)`

Selects the nearest visible mapped window whose center lies in the requested direction from the focused window. Distance strongly favors alignment on the cross axis. Candidates include only each output's active workspace and span master/stack, floating, and adjacent-output windows. With no current focus, selects the first window on the preferred output; with no candidate or an active fullscreen window, leaves focus unchanged.

##### `void close_focused()`

Sends the xdg-toplevel close request to the focused window when one exists.

##### `void switch_workspace(int workspace)`

Selects a different valid workspace on the focused or pointer output. Ends pointer grabs, exits that output's fullscreen window, recomputes all output visibility and layouts, refreshes pointer focus, and focuses the first visible window or clears keyboard focus. Null outputs, invalid numbers, and the already-active workspace cause no change.

##### `void move_focused_to_workspace(int workspace)`

Moves the focused window to a different valid workspace without switching to it. Ends pointer grabs, exits its fullscreen state, clears and deactivates its keyboard focus before hiding it, recomputes layouts, refreshes pointer focus, and focuses the first remaining visible window on the source output. Invalid or missing focus and same-workspace moves cause no change.

##### `void promote_focused()`

Swaps the focused window and current master in the ownership/order vector, then recomputes their output. Does nothing for absent or floating focus, a single window, or an existing master.

##### `void swap_focused(int direction)`

Finds the focused window among mapped, non-floating windows on its output and swaps its ownership-vector position with the adjacent window in `direction`. Positive and negative directions select the next and previous entry. Absent/floating focus, fullscreen, zero direction, and either boundary cause no change; successful swaps rearrange the output without moving focus.

##### `void adjust_master(double delta)`

Adds `delta` to the current output's master ratio, clamps it to `[0.2, 0.8]`, and retiles that output.

##### `void adjust_stack(double delta)`

Adjusts the focused non-floating right-column window's `stack_weight`, clamped to `[0.2, 5.0]`, and rearranges its output. It does nothing for master, floating, absent, or fullscreen focus, or when fewer than two stack windows are present.

##### `void set_fullscreen(Toplevel& toplevel, bool enabled)`

Enables or disables fullscreen for a mapped window, updates the client protocol state, and retiles. Enabling requires an output-assigned window on that output's active workspace, disables any previous fullscreen window, and focuses the new one. Disabling remains valid during workspace and output transitions.

##### `void make_floating(Toplevel& toplevel, bool centered)`

Prepares a mapped, output-assigned window for floating. Entering floating captures committed content dimensions and current layout coordinates, clears xdg tiled edges, and focuses the window. Existing floating geometry is retained. `centered` clears `floating_positioned` so the next arrangement centers the decorated bounds once. Floating a fullscreen window first disables fullscreen.

##### `void toggle_floating()`

Returns focused floating focus through `tile_focused`, or enters floating at the current size and position and recomputes all layouts. Missing, unmapped, or unassigned focus has no effect.

##### `void resize_focused(int width, int height)`

Floats and centers the focused window, stores its absolute requested content dimensions, and recomputes all layouts.

##### `void resize_focused_by(int delta_width, int delta_height)`

Floats the focused window without recentering it, adds signed deltas to its content dimensions, clamps each result to `[1, 16384]`, and recomputes all layouts.

##### `void tile_focused()`

Clears focused floating state, ends its active grab if any, restores all xdg tiled edges, and recomputes all layouts.

##### `void begin_interactive_move(Toplevel& toplevel, bool client_request = true)`

Floats and focuses an eligible visible, non-fullscreen window, captures its position, size, and pointer coordinates, enters `CursorMode::move`, selects the move cursor, and recomputes layouts. `client_request` records whether the originating xdg-shell client received the initiating button press and therefore needs its release event.

##### `void begin_interactive_resize(Toplevel& toplevel, std::uint32_t edges, bool client_request = true)`

Floats and focuses an eligible visible, non-fullscreen window, captures pointer and window geometry plus the requested `wlr_edges` bitmask, enters `CursorMode::resize`, selects the matching directional or corner resize cursor, and recomputes layouts. `client_request` controls release-event forwarding.

##### `void begin_interactive_stack_resize(Toplevel& toplevel)`

Starts a non-client vertical grab for an eligible right-column window when at least two stack windows exist. Captures the window's initial weight, total stack weight, current combined stack cell height, and pointer position; focuses the window and selects a vertical resize cursor. Master, floating, fullscreen, and invalid targets do nothing.

##### `void process_interactive_motion()`

Moves the grabbed window by pointer displacement, resizes a floating window according to grabbed edges, or adjusts a stack window's weight by vertical displacement scaled by the grab's total weight and available stack cell height. Left/top floating resizing also moves content so the opposite edge remains anchored. Floating results and stack weights are clamped to their supported ranges and arranged on the grabbed window's output. Invalid grab state ends the grab.

##### `void end_interactive()`

Restores passthrough mode, clears the borrowed grabbed pointer, client-request flag, resize edges, and captured stack-resize state, and restores the default cursor when cursor resources exist. Safe during partial initialization and repeated cleanup.

##### `void position_toplevel(Toplevel& toplevel, int x, int y)`

Stores the intended output-layout coordinates of the window's content geometry and synchronizes the scene node and decorations.

##### `void update_decoration(Toplevel& toplevel)`

Reapplies the stored content position directly to the wlroots xdg scene node, whose origin already matches the xdg window geometry, then positions and sizes the four border rectangles around that geometry without applying geometry offsets a second time. Enables borders only for non-fullscreen windows when borders and geometry have positive dimensions, and applies the focused accent or inactive color. Running this on every surface commit keeps client-side geometry changes from separating borders from their windows.

##### `wlr_box arrange_layers(Output& output, const wlr_box& full_area)`

Arranges initialized layer surfaces in background, bottom, top, and overlay order, reparenting surfaces after layer changes. Positive exclusive zones shrink and return the usable area. Unmapped surfaces do not reserve space after their initial configure. Fullscreen hides and excludes non-overlay layers.

##### `void arrange_output(Output& output)`

Computes the usable output area through `arrange_layers`, then computes and applies scene positions and xdg configure sizes for active-workspace windows through a local `configure` helper. The helper sends the new size before storing the content position; for bordered tiles, it subtracts twice the configured border width from each dimension and offsets content by the border thickness so the complete decoration fits inside its assigned cell. A fullscreen window fills the full output without borders and hides its peers and non-overlay layer surfaces. Floating windows retain explicit content dimensions and persistent positions; an unpositioned floating window is centered including borders once. One tiled window fills the gapped output. Multiple tiled windows use a ratio-sized master on the left and a weighted vertical stack on the right. Stack gaps are excluded before proportional distribution, each window retains at least one cell pixel, and the final window receives the remainder. xdg window geometry offsets are not applied twice.

##### `void arrange_all()`

Refreshes and arranges every output's active workspace, then hides mapped windows that have no assigned output or belong to an inactive workspace.

##### `void spawn(std::string_view command)`

Runs a nonempty command through `/bin/sh -c` using double `fork`. The intermediate child is reaped with `waitpid`; the grandchild execs the shell or exits `127` on failure. Errors are logged.

#### Private static event callbacks

Each callback has the signature `void(wl_listener*, void*)`, recovers its containing `Server`, `Output`, `Keyboard`, `Toplevel`, `Popup`, or `LayerSurface` with `wl_container_of`, and adapts a wlroots signal to the methods above or to a wlroots notification. The `void*` event argument is named `data` when used.

| Function | Signal handled and behavior |
| --- | --- |
| `server_new_output` | Backend `new_output`; calls `on_new_output`. |
| `output_frame` | Output `frame`; commits the scene output and sends frame-done with the monotonic time. |
| `output_request_state` | Output `request_state`; commits the requested state and, on success, refreshes and retiles. |
| `output_destroy` | Output `destroy`; calls `on_output_destroy`. |
| `server_new_input` | Backend `new_input`; calls `on_new_input`. |
| `keyboard_modifiers` | Keyboard `modifiers`; makes the device active and forwards modifier state to the seat. |
| `keyboard_key` | Keyboard `key`; translates keycodes to keysyms, consumes configured bindings on key press, and forwards other key events. When Shift produces no binding match, it retries the active layout's unshifted level so bindings such as Alt+Shift+1 work when the shifted symbol is `!`. |
| `keyboard_destroy` | Device `destroy`; erases the keyboard wrapper and updates seat capabilities. |
| `cursor_motion` | Relative pointer motion; moves the cursor and performs hit-testing/focus notification. |
| `cursor_motion_absolute` | Absolute pointer motion; warps to normalized coordinates and performs hit-testing/focus notification. |
| `cursor_button` | Pointer button; ends an active grab on release and forwards that release only for client-requested grabs. Alt+Left consumes the press and starts floating movement. Alt+Right consumes the press and starts corner-based floating resize or vertical stack resize. Ordinary presses focus a toplevel or empty space without clearing launcher focus when a layer surface is pressed, then forward the button event. |
| `cursor_axis` | Pointer axis; forwards orientation, delta, discrete delta, source, and relative direction. |
| `cursor_frame` | Pointer frame; forwards pointer event grouping to the seat. |
| `seat_request_cursor` | Seat cursor request; accepts a client cursor only from the pointer-focused client. |
| `seat_pointer_focus_change` | Pointer focus change; restores the default cursor when focus becomes null. |
| `seat_request_selection` | Selection request; installs the proposed clipboard source with its serial. |
| `server_new_toplevel` | xdg-shell `new_toplevel`; calls `on_new_toplevel`. |
| `server_new_decoration` | xdg-decoration `new_toplevel_decoration`; resolves the `Toplevel` through its scene data, registers request/destroy listeners, and applies server-side mode when initialized. |
| `toplevel_map` | Surface `map`; calls `on_toplevel_map`. |
| `toplevel_unmap` | Surface `unmap`; calls `on_toplevel_unmap`. |
| `toplevel_commit` | Surface `commit`; on initial commit sends all tiled edges, fullscreen capability, and an unconstrained initial size; applies deferred server-side decoration mode and synchronizes scene position and decoration geometry. |
| `toplevel_destroy` | Toplevel `destroy`; calls `on_toplevel_destroy`. |
| `toplevel_decoration_request_mode` | Decoration `request_mode`; calls `set_server_decoration` to enforce server-side mode after initialization. |
| `toplevel_decoration_destroy` | Decoration `destroy`; removes both decoration listeners and clears the borrowed pointer. |
| `toplevel_request_move` | Move request; starts pointer-driven floating movement for an initialized surface. |
| `toplevel_request_resize` | Resize request; reads the event's edge mask and starts pointer-driven floating resizing for an initialized surface. |
| `toplevel_request_maximize` | Maximize request; sends the non-maximized configure state for initialized surfaces. |
| `toplevel_request_fullscreen` | Fullscreen request; applies `requested.fullscreen` for initialized surfaces. |
| `toplevel_request_minimize` | Minimize request; acknowledges initialized surfaces without changing tiling. |
| `server_new_popup` | xdg-shell `new_popup`; calls `on_new_popup`. |
| `server_new_layer_surface` | Layer-shell `new_surface`; calls `on_new_layer_surface`. |
| `layer_surface_map`, `layer_surface_unmap` | Surface map/unmap; call the corresponding layer-surface methods. |
| `layer_surface_commit` | Surface commit; recomputes layer and toplevel layouts. |
| `layer_surface_destroy` | Layer-surface destroy; calls `on_layer_surface_destroy`. |
| `popup_commit` | Popup surface `commit`; schedules the required initial configure. |
| `popup_destroy` | Popup `destroy`; calls `on_popup_destroy`. |

#### Server data members

| Member | Description |
| --- | --- |
| `wl_display* display_` | Owned libwayland display and event loop. |
| `wlr_backend* backend_` | Owned automatic wlroots backend. |
| `wlr_renderer* renderer_` | Owned renderer shared by outputs and the compositor global. |
| `wlr_allocator* allocator_` | Owned buffer allocator. |
| `wlr_scene* scene_` | Owned root scene graph. |
| `wlr_scene_tree* background_tree_` | Lowest scene layer containing output backgrounds and background layer surfaces. |
| `wlr_scene_tree* bottom_tree_` | Bottom layer-shell scene tree below toplevels. |
| `wlr_scene_tree* window_tree_` | Scene layer containing toplevels and their popups. |
| `wlr_scene_tree* top_tree_` | Top layer-shell scene tree above normal toplevels. |
| `wlr_scene_tree* overlay_tree_` | Highest layer-shell scene tree, also visible during fullscreen. |
| `wlr_scene_output_layout* scene_layout_` | Scene-to-output-layout attachment. |
| `wlr_output_layout* output_layout_` | Logical arrangement of connected outputs. |
| `wlr_xdg_shell* xdg_shell_` | xdg-shell global and toplevel/popup event source. |
| `wlr_layer_shell_v1* layer_shell_` | wlr-layer-shell global and layer-surface event source. |
| `wlr_xdg_decoration_manager_v1* xdg_decoration_manager_` | Display-owned xdg-decoration global; every new toplevel decoration is configured for server-side mode. |
| `wlr_xdg_output_manager_v1* xdg_output_manager_` | Display-owned xdg-output global used by clients such as Waybar to discover logical outputs. |
| `wlr_cursor* cursor_` | Shared cursor position, input aggregation, and image. |
| `wlr_xcursor_manager* cursor_manager_` | Default Xcursor theme manager. |
| `wlr_seat* seat_` | Wayland seat for keyboard, pointer, and clipboard state. |
| `std::vector<std::unique_ptr<Output>> outputs_` | Owned connected output wrappers; order also provides fallback selection. |
| `std::vector<std::unique_ptr<Keyboard>> keyboards_` | Owned connected keyboard wrappers. |
| `std::vector<std::unique_ptr<Toplevel>> toplevels_` | Owned toplevel wrappers; mapped relative order defines master and stack order. |
| `std::vector<std::unique_ptr<Popup>> popups_` | Owned popup wrappers. |
| `std::vector<std::unique_ptr<LayerSurface>> layer_surfaces_` | Owned layer-surface wrappers. |
| `Toplevel* focused_` | Non-owning currently focused window, or `nullptr`. |
| `LayerSurface* focused_layer_` | Non-owning layer surface holding exclusive keyboard focus, or `nullptr`. |
| `Toplevel* fullscreen_` | Non-owning active fullscreen window, or `nullptr`. |
| `CursorMode cursor_mode_` | Ordinary pointer passthrough, interactive move, or interactive resize state. |
| `Toplevel* grabbed_` | Non-owning window receiving interactive pointer motion, or `nullptr`. |
| `std::uint32_t resize_edges_` | Active `wlr_edges` bitmask for interactive resizing. |
| `bool grab_from_client_` | Whether the client received the initiating press and must receive the grab-ending release. |
| `double grab_stack_weight_` | Focused stack window's weight captured at the start of a vertical stack grab. |
| `double grab_stack_total_weight_` | Total right-column weight captured for pointer-to-weight scaling. |
| `int grab_stack_available_height_` | Combined current stack cell height used for pointer-to-weight scaling. |
| `double grab_cursor_x_`, `double grab_cursor_y_` | Pointer coordinates captured when the grab began. |
| `int grab_x_`, `int grab_y_` | Floating content coordinates captured when the grab began. |
| `int grab_width_`, `int grab_height_` | Floating content dimensions captured when the grab began. |
| `Config config_` | Terminal, launcher, status bar, palette, dimensions, layout ratio, and hotkey configuration. |
| `IpcServer ipc_` | Owned local command server. |
| `wl_listener new_output_` | Backend output-discovery registration. |
| `wl_listener new_input_` | Backend input-discovery registration. |
| `wl_listener new_toplevel_` | xdg-shell toplevel-discovery registration. |
| `wl_listener new_decoration_` | xdg-decoration toplevel-decoration discovery registration. |
| `wl_listener new_popup_` | xdg-shell popup-discovery registration. |
| `wl_listener new_layer_surface_` | Layer-shell surface-discovery registration. |
| `wl_listener cursor_motion_` | Relative cursor-motion registration. |
| `wl_listener cursor_motion_absolute_` | Absolute cursor-motion registration. |
| `wl_listener cursor_button_` | Cursor-button registration. |
| `wl_listener cursor_axis_` | Cursor-axis registration. |
| `wl_listener cursor_frame_` | Cursor-frame registration. |
| `wl_listener request_cursor_` | Client cursor-image request registration. |
| `wl_listener pointer_focus_change_` | Pointer focus-change registration. |
| `wl_listener request_selection_` | Clipboard-selection request registration. |

The `friend struct Output`, `friend struct Keyboard`, `friend struct Toplevel`, `friend struct Popup`, and `friend struct LayerSurface` declarations let wrapper destructors use the server's idempotent private listener-removal helper without exposing it as public API.

## `src/services`

The Go module `gcwm/services` requires Go 1.22 and uses only the standard library. The operational guide, complete HTTP request/response schemas, and examples are in [the Go services manual](SERVICES.md). All service packages are beneath Go's `internal` boundary.

### `cmd/gcwm-services/main.go`

#### `func main()`

Resolves the default listener from `GCWM_SERVICE_ADDR`, falling back to `127.0.0.1:8765`, and parses `-addr` and `-socket`. Constructs `compositor.Client`, injects it into `windows.Service` and `api.Server`, and leaves the other concrete services at their zero values. The HTTP read-header, read, write, and idle timeouts are 5, 10, 20, and 60 seconds. Runs `ListenAndServe` in a goroutine, handles SIGINT/SIGTERM through `signal.NotifyContext`, and allows five seconds for graceful shutdown. Listener failures are fatal; normal `http.ErrServerClosed` is ignored.

### `internal/api/server.go`

#### `type Server`

| Field | Type and purpose |
| --- | --- |
| `Windows` | `windows.Service` used for compositor status, workspace switching/transfer, absolute/relative resize, float/tile, swap, and stack-resize handlers. |
| `Apps` | `apps.Service` used for direct executable launch. |
| `System` | `sysinfo.Service` used for host metrics. |
| `Power` | `power.Service` used for allowlisted `systemctl` actions. |

#### `func (Server) Routes() http.Handler`

Creates an `http.ServeMux` and registers `GET /healthz`, `GET /v1/compositor/status`, `POST /v1/workspaces/switch`, `POST /v1/windows/workspace`, `POST /v1/windows/resize`, `POST /v1/windows/resize-by`, `POST /v1/windows/float`, `POST /v1/windows/tile`, `POST /v1/windows/swap`, `POST /v1/windows/stack/resize`, `POST /v1/apps`, `GET /v1/system`, and `POST /v1/power`. Health is handled by a closure that returns `{"status":"ok"}` without checking external services.

#### Handler methods

All handlers have the Go HTTP handler signature `func(http.ResponseWriter, *http.Request)` and value receivers.

| Method | Behavior and error mapping |
| --- | --- |
| `compositorStatus` | Calls `Windows.Status`; returns the native status string in a JSON object, or 502 on IPC failure. |
| `switchWorkspace` | Decodes and validates `workspace` as 1–9, calls `SwitchWorkspace`, and returns the selected number; malformed input is 400 and IPC failure is 502. |
| `moveWindowToWorkspace` | Decodes and validates `workspace` as 1–9, calls `MoveFocusedToWorkspace`, and returns the destination number; malformed input is 400 and IPC failure is 502. |
| `resizeWindow` | Decodes integer `width` and `height`, enforces 1–16384, calls `ResizeFocused`, and returns the dimensions and `floating:true`; malformed input is 400 and IPC failure is 502. |
| `resizeWindowBy` | Decodes signed `delta_width` and `delta_height`, enforces -16384–16384, calls `ResizeFocusedBy`, and returns both deltas and `floating:true`; malformed input is 400 and IPC failure is 502. |
| `floatWindow` | Calls `FloatFocused` to toggle floating and returns `status:ok`, or 502 on IPC failure. The response does not infer the resulting mode. |
| `tileWindow` | Calls `TileFocused` and returns `floating:false`, or 502 on IPC failure. |
| `swapWindow` | Decodes and validates `direction` as `next` or `previous`, calls `SwapFocused`, and returns the direction; malformed input is 400 and IPC failure is 502. |
| `resizeStack` | Decodes and validates `direction` as `increase` or `decrease`, calls `ResizeStack`, and returns the direction; malformed input is 400 and IPC failure is 502. |
| `launchApp` | Decodes `command` and optional `args`, calls `Apps.Launch`, and returns its `Result` with 202; malformed input is 400 and lookup/start failure is 422. |
| `systemInfo` | Calls `System.Collect` with the request context and returns its snapshot, or 500 on collection failure. |
| `powerAction` | Decodes and allowlists `action`, calls `Power.Execute`, and returns 202 when successful; malformed input/action is 400 and execution failure is 500. |

#### `func decodeJSON(http.ResponseWriter, *http.Request, any) error`

Wraps the body in `http.MaxBytesReader` with a 65536-byte limit, rejects unknown fields, decodes one destination value, and requires EOF after that value. Errors identify invalid JSON or multiple values.

#### `func writeError(http.ResponseWriter, int, error)`

Writes `{"error":err.Error()}` at the supplied status through `writeJSON`.

#### `func writeJSON(http.ResponseWriter, int, any)`

Sets `Content-Type: application/json`, writes the status, and JSON-encodes the value with a trailing newline. Encoding failure after the response starts is ignored.

### `internal/compositor/client.go`

#### `var socketSequence atomic.Uint64`

Supplies a process-unique sequence for abstract datagram peer names.

#### `type Client`

`SocketPath string` is an optional explicit GCWM socket path, normally populated from `-socket` or `GCWM_SOCKET`.

#### `func (Client) Command(context.Context, string) (string, error)`

Rejects whitespace-only commands, resolves the remote path, and creates a unique abstract Unix datagram peer named `gcwm-services-PID-SEQUENCE`. Applies a two-second deadline or an earlier context deadline, sends one command, reads at most 16384 bytes, trims whitespace, and validates `ok`/`error`. Returns the complete native `ok` reply. Native errors, invalid replies, and operating-system failures become contextual Go errors. The peer socket is closed on return.

#### `func (Client) socketPath() (string, error)`

Returns `SocketPath` when nonempty, then `GCWM_SOCKET`, otherwise `$XDG_RUNTIME_DIR/gcwm-$WAYLAND_DISPLAY.sock`. Missing environment values produce descriptive errors.

### `internal/windows/service.go`

#### `type Service`

`Compositor compositor.Client` supplies native command transport.

#### `func (Service) ResizeFocused(context.Context, int, int) error`

Validates that width and height are each 1–16384 and sends `resize WIDTH HEIGHT`. Returns validation or IPC errors.

#### `func (Service) ResizeFocusedBy(context.Context, int, int) error`

Validates that both signed deltas are from -16384 through 16384 and sends `resize-by DELTA_WIDTH DELTA_HEIGHT`. The compositor floats the window if necessary and clamps resulting dimensions.

#### `func (Service) FloatFocused(context.Context) error`

Sends `float` to toggle focused-window floating and returns any IPC error.

#### `func (Service) TileFocused(context.Context) error`

Sends `tile` and returns any IPC error.

#### `func (Service) SwapFocused(context.Context, string) error`

Validates `next` or `previous` and sends `swap-next` or `swap-prev`, respectively.

#### `func (Service) ResizeStack(context.Context, string) error`

Validates `increase` or `decrease` and sends `stack-increase` or `stack-decrease`, respectively.

#### `func (Service) SwitchWorkspace(context.Context, int) error`

Validates a workspace number from 1 through 9 and sends `workspace NUMBER`.

#### `func (Service) MoveFocusedToWorkspace(context.Context, int) error`

Validates a workspace number from 1 through 9 and sends `move-to-workspace NUMBER`.

#### `func (Service) Status(context.Context) (string, error)`

Sends `status` and returns the native reply or an IPC error.

### `internal/apps/service.go`

#### `type Result`

| Field | JSON name and meaning |
| --- | --- |
| `PID int` | `pid`; the started process ID. |
| `Command string` | `command`; the resolved executable path. |

#### `type Service`

An empty concrete type with no configuration or mutable state.

#### `func (Service) Launch(string, []string) (Result, error)`

Rejects blank commands, resolves the executable with `exec.LookPath`, starts it with literal arguments and `SysProcAttr{Setsid:true}`, asynchronously calls `Wait` to reap it, and returns its PID and resolved path. The process is independent of the HTTP request lifetime. Lookup and start failures are wrapped with operation context.

### `internal/sysinfo/service.go`

#### Snapshot field types

| Type | Fields and JSON names |
| --- | --- |
| `Snapshot` | `Timestamp time.Time` (`timestamp`), `Hostname string` (`hostname`), `Platform string` (`platform`), `CPU CPU` (`cpu`), `Memory Memory` (`memory`), `LoadAverage Load` (`load_average`), `UptimeSeconds float64` (`uptime_seconds`). |
| `CPU` | `UsagePercent float64` (`usage_percent`), `LogicalCores int` (`logical_cores`). |
| `Memory` | `TotalBytes`, `UsedBytes`, `AvailableBytes uint64` (`total_bytes`, `used_bytes`, `available_bytes`), and `UsagePercent float64` (`usage_percent`). |
| `Load` | `One`, `Five`, `Fifteen float64` (`one`, `five`, `fifteen`). |

#### `type Service`

`SampleInterval time.Duration` selects the delay between CPU samples. Zero or negative values select 150 ms.

#### `func (Service) Collect(context.Context) (Snapshot, error)`

Reads aggregate CPU counters, waits for the sample interval or cancellation, reads them again, and rejects non-advancing totals. Computes non-idle utilization where idle includes `idle` and `iowait`. Collects memory, load, uptime, hostname, `runtime.GOOS`, `runtime.NumCPU`, and a UTC timestamp. Every parser or hostname failure returns an empty snapshot and a contextual error.

#### Procfs parsers

| Function | Source and result |
| --- | --- |
| `readCPU() (uint64, uint64, error)` | Parses the aggregate `cpu` row and first eight counters in `/proc/stat`; returns idle-plus-iowait and total jiffies. |
| `readMemory() (Memory, error)` | Parses `MemTotal` and `MemAvailable` in `/proc/meminfo`, converts KiB to bytes, validates totals, and derives used bytes and percentage. |
| `readLoad() (Load, error)` | Parses the first three floating-point values in `/proc/loadavg`. |
| `readUptime() (float64, error)` | Parses the first floating-point value in `/proc/uptime`. |

### `internal/power/service.go`

#### `var actions`

A `map[string]struct{}` allowlist containing `suspend`, `hibernate`, `reboot`, and `poweroff`.

#### `type Service`

An empty concrete type with no configuration or mutable state.

#### `func (Service) Execute(context.Context, string) error`

Validates the action, resolves `systemctl`, and executes it directly with a 15-second derived context. Returns nil on exit success. Errors include validation, lookup, timeout, exit status, and trimmed combined command output when available.

## `src/compositor/wlroots.hpp`

This header contains no authored functions, structs, classes, or data members. It centralizes the wlroots C includes inside `extern "C"`. Around `wlr/render/color.h` and `wlr/types/wlr_scene.h`, it temporarily replaces the `static` keyword so C99 declarations such as `float color[static 4]` parse as C++; `push_macro`/`pop_macro` restore the keyword immediately afterward. It similarly renames the C `namespace` field while including `wlr_layer_shell_v1.h`, because `namespace` is a C++ keyword. The layer-shell protocol header itself is generated under `build/obj` from the vendored upstream XML by `wayland-scanner`.

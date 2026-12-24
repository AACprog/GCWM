#pragma once

#include "config.hpp"
#include "ipc.hpp"

#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <wayland-server-core.h>
#include <xkbcommon/xkbcommon.h>

struct wlr_allocator;
struct wlr_backend;
struct wlr_box;
struct wlr_cursor;
struct wlr_input_device;
struct wlr_keyboard;
struct wlr_layer_shell_v1;
struct wlr_layer_surface_v1;
struct wlr_output;
struct wlr_output_layout;
struct wlr_output_layout_output;
struct wlr_renderer;
struct wlr_scene;
struct wlr_scene_layer_surface_v1;
struct wlr_scene_output;
struct wlr_scene_output_layout;
struct wlr_scene_rect;
struct wlr_scene_tree;
struct wlr_seat;
struct wlr_surface;
struct wlr_xcursor_manager;
struct wlr_xdg_decoration_manager_v1;
struct wlr_xdg_output_manager_v1;
struct wlr_xdg_toplevel_decoration_v1;
struct wlr_xdg_popup;
struct wlr_xdg_shell;
struct wlr_xdg_toplevel;

namespace gcwm {

class Server;

struct Output {
    Output(Server& server, wlr_output& output);
    ~Output();

    Server& server;
    wlr_output* output;
    wlr_scene_output* scene_output = nullptr;
    wlr_scene_rect* background = nullptr;
    double master_ratio = 0.55;
    int workspace = 1;
    wl_listener frame = {};
    wl_listener request_state = {};
    wl_listener destroy = {};
};

struct Keyboard {
    Keyboard(Server& server, wlr_keyboard& keyboard);
    ~Keyboard();

    Server& server;
    wlr_keyboard* keyboard;
    wl_listener modifiers = {};
    wl_listener key = {};
    wl_listener destroy = {};
};

struct Toplevel {
    Toplevel(Server& server, wlr_xdg_toplevel& toplevel);
    ~Toplevel();

    Server& server;
    wlr_xdg_toplevel* toplevel;
    wlr_xdg_toplevel_decoration_v1* decoration = nullptr;
    wlr_scene_tree* scene_tree = nullptr;
    Output* output = nullptr;
    int workspace = 0;
    bool mapped = false;
    bool fullscreen = false;
    bool floating = false;
    int floating_width = 1;
    int floating_height = 1;
    int floating_x = 0;
    int floating_y = 0;
    bool floating_positioned = false;
    double stack_weight = 1.0;
    int layout_x = 0;
    int layout_y = 0;
    bool positioned = false;
    std::array<wlr_scene_rect*, 4> borders = {};
    wl_listener map = {};
    wl_listener unmap = {};
    wl_listener commit = {};
    wl_listener destroy = {};
    wl_listener decoration_request_mode = {};
    wl_listener decoration_destroy = {};
    wl_listener request_move = {};
    wl_listener request_resize = {};
    wl_listener request_maximize = {};
    wl_listener request_fullscreen = {};
    wl_listener request_minimize = {};
};

struct Popup {
    Popup(Server& server, wlr_xdg_popup& popup);
    ~Popup();

    Server& server;
    wlr_xdg_popup* popup;
    wl_listener commit = {};
    wl_listener destroy = {};
};

struct LayerSurface {
    LayerSurface(Server& server, wlr_layer_surface_v1& layer_surface);
    ~LayerSurface();

    Server& server;
    wlr_layer_surface_v1* layer_surface;
    wlr_scene_layer_surface_v1* scene_layer_surface = nullptr;
    Output* output = nullptr;
    bool mapped = false;
    wl_listener map = {};
    wl_listener unmap = {};
    wl_listener commit = {};
    wl_listener destroy = {};
};

class Server {
public:
    Server() = default;
    ~Server();

    bool initialize();
    bool start(std::string_view startup_command = {});
    void run();
    void set_config(Config config);
    void set_terminal(std::string terminal);
    std::string execute_command(std::string_view command);

private:
    friend struct Output;
    friend struct Keyboard;
    friend struct Toplevel;
    friend struct Popup;
    friend struct LayerSurface;

    enum class FocusDirection {
        left,
        right,
        up,
        down,
    };

    enum class CursorMode {
        passthrough,
        move,
        resize,
        stack_resize,
    };

    void shutdown();
    void add_listener(wl_listener& listener, wl_signal& signal,
        wl_notify_func_t callback);
    void remove_listener(wl_listener& listener);

    void on_new_output(wlr_output& output);
    void on_output_destroy(Output& output);
    void refresh_output(Output& output);
    void on_new_input(wlr_input_device& device);
    void add_keyboard(wlr_input_device& device);
    void update_seat_capabilities();
    bool handle_keybinding(Keyboard& keyboard, xkb_keysym_t symbol,
        std::uint32_t modifiers);
    void process_cursor_motion(std::uint32_t time_msec);
    Toplevel* toplevel_at(double layout_x, double layout_y,
        wlr_surface** surface, double* surface_x, double* surface_y);

    void on_new_toplevel(wlr_xdg_toplevel& toplevel);
    void set_server_decoration(Toplevel& toplevel);
    void on_toplevel_map(Toplevel& toplevel);
    void on_toplevel_unmap(Toplevel& toplevel);
    void on_toplevel_destroy(Toplevel& toplevel);
    void on_new_popup(wlr_xdg_popup& popup);
    void on_popup_destroy(Popup& popup);
    void on_new_layer_surface(wlr_layer_surface_v1& layer_surface);
    void on_layer_surface_map(LayerSurface& layer_surface);
    void on_layer_surface_unmap(LayerSurface& layer_surface);
    void on_layer_surface_destroy(LayerSurface& layer_surface);

    Output* output_at_cursor();
    Output* output_for_focus();
    std::vector<Toplevel*> mapped_windows(Output* output) const;
    void focus_toplevel(Toplevel* toplevel);
    void focus_next(int direction);
    void focus_direction(FocusDirection direction);
    void close_focused();
    void switch_workspace(int workspace);
    void move_focused_to_workspace(int workspace);
    void promote_focused();
    void swap_focused(int direction);
    void adjust_master(double delta);
    void adjust_stack(double delta);
    void set_fullscreen(Toplevel& toplevel, bool enabled);
    void make_floating(Toplevel& toplevel, bool centered);
    void toggle_floating();
    void resize_focused(int width, int height);
    void resize_focused_by(int delta_width, int delta_height);
    void tile_focused();
    void begin_interactive_move(Toplevel& toplevel, bool client_request = true);
    void begin_interactive_resize(Toplevel& toplevel, std::uint32_t edges,
        bool client_request = true);
    void begin_interactive_stack_resize(Toplevel& toplevel);
    void process_interactive_motion();
    void end_interactive();
    void position_toplevel(Toplevel& toplevel, int x, int y);
    void update_decoration(Toplevel& toplevel);
    wlr_box arrange_layers(Output& output, const wlr_box& full_area);
    void arrange_output(Output& output);
    void arrange_all();
    void spawn(std::string_view command);

    static void server_new_output(wl_listener* listener, void* data);
    static void output_frame(wl_listener* listener, void* data);
    static void output_request_state(wl_listener* listener, void* data);
    static void output_destroy(wl_listener* listener, void* data);
    static void server_new_input(wl_listener* listener, void* data);
    static void keyboard_modifiers(wl_listener* listener, void* data);
    static void keyboard_key(wl_listener* listener, void* data);
    static void keyboard_destroy(wl_listener* listener, void* data);
    static void cursor_motion(wl_listener* listener, void* data);
    static void cursor_motion_absolute(wl_listener* listener, void* data);
    static void cursor_button(wl_listener* listener, void* data);
    static void cursor_axis(wl_listener* listener, void* data);
    static void cursor_frame(wl_listener* listener, void* data);
    static void seat_request_cursor(wl_listener* listener, void* data);
    static void seat_pointer_focus_change(wl_listener* listener, void* data);
    static void seat_request_selection(wl_listener* listener, void* data);
    static void server_new_toplevel(wl_listener* listener, void* data);
    static void server_new_decoration(wl_listener* listener, void* data);
    static void toplevel_map(wl_listener* listener, void* data);
    static void toplevel_unmap(wl_listener* listener, void* data);
    static void toplevel_commit(wl_listener* listener, void* data);
    static void toplevel_destroy(wl_listener* listener, void* data);
    static void toplevel_decoration_request_mode(wl_listener* listener, void* data);
    static void toplevel_decoration_destroy(wl_listener* listener, void* data);
    static void toplevel_request_move(wl_listener* listener, void* data);
    static void toplevel_request_resize(wl_listener* listener, void* data);
    static void toplevel_request_maximize(wl_listener* listener, void* data);
    static void toplevel_request_fullscreen(wl_listener* listener, void* data);
    static void toplevel_request_minimize(wl_listener* listener, void* data);
    static void server_new_popup(wl_listener* listener, void* data);
    static void server_new_layer_surface(wl_listener* listener, void* data);
    static void layer_surface_map(wl_listener* listener, void* data);
    static void layer_surface_unmap(wl_listener* listener, void* data);
    static void layer_surface_commit(wl_listener* listener, void* data);
    static void layer_surface_destroy(wl_listener* listener, void* data);
    static void popup_commit(wl_listener* listener, void* data);
    static void popup_destroy(wl_listener* listener, void* data);

    wl_display* display_ = nullptr;
    wlr_backend* backend_ = nullptr;
    wlr_renderer* renderer_ = nullptr;
    wlr_allocator* allocator_ = nullptr;
    wlr_scene* scene_ = nullptr;
    wlr_scene_tree* background_tree_ = nullptr;
    wlr_scene_tree* bottom_tree_ = nullptr;
    wlr_scene_tree* window_tree_ = nullptr;
    wlr_scene_tree* top_tree_ = nullptr;
    wlr_scene_tree* overlay_tree_ = nullptr;
    wlr_scene_output_layout* scene_layout_ = nullptr;
    wlr_output_layout* output_layout_ = nullptr;
    wlr_xdg_shell* xdg_shell_ = nullptr;
    wlr_layer_shell_v1* layer_shell_ = nullptr;
    wlr_xdg_decoration_manager_v1* xdg_decoration_manager_ = nullptr;
    wlr_xdg_output_manager_v1* xdg_output_manager_ = nullptr;
    wlr_cursor* cursor_ = nullptr;
    wlr_xcursor_manager* cursor_manager_ = nullptr;
    wlr_seat* seat_ = nullptr;

    std::vector<std::unique_ptr<Output>> outputs_;
    std::vector<std::unique_ptr<Keyboard>> keyboards_;
    std::vector<std::unique_ptr<Toplevel>> toplevels_;
    std::vector<std::unique_ptr<Popup>> popups_;
    std::vector<std::unique_ptr<LayerSurface>> layer_surfaces_;
    Toplevel* focused_ = nullptr;
    LayerSurface* focused_layer_ = nullptr;
    Toplevel* fullscreen_ = nullptr;
    CursorMode cursor_mode_ = CursorMode::passthrough;
    Toplevel* grabbed_ = nullptr;
    std::uint32_t resize_edges_ = 0;
    bool grab_from_client_ = false;
    double grab_stack_weight_ = 0.0;
    double grab_stack_total_weight_ = 0.0;
    int grab_stack_available_height_ = 0;
    double grab_cursor_x_ = 0.0;
    double grab_cursor_y_ = 0.0;
    int grab_x_ = 0;
    int grab_y_ = 0;
    int grab_width_ = 0;
    int grab_height_ = 0;
    Config config_;
    IpcServer ipc_;

    wl_listener new_output_ = {};
    wl_listener new_input_ = {};
    wl_listener new_toplevel_ = {};
    wl_listener new_decoration_ = {};
    wl_listener new_popup_ = {};
    wl_listener new_layer_surface_ = {};
    wl_listener cursor_motion_ = {};
    wl_listener cursor_motion_absolute_ = {};
    wl_listener cursor_button_ = {};
    wl_listener cursor_axis_ = {};
    wl_listener cursor_frame_ = {};
    wl_listener request_cursor_ = {};
    wl_listener pointer_focus_change_ = {};
    wl_listener request_selection_ = {};
};

} // namespace gcwm

#include "server.hpp"
#include "wlroots.hpp"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <sstream>
#include <utility>

#include <linux/input-event-codes.h>
#include <sys/wait.h>
#include <unistd.h>

namespace gcwm {

namespace {
constexpr double minimum_master_ratio = 0.2;
constexpr double maximum_master_ratio = 0.8;
constexpr double minimum_stack_weight = 0.2;
constexpr double maximum_stack_weight = 5.0;
constexpr double stack_resize_step = 0.1;
constexpr int floating_resize_step = 50;
constexpr int minimum_window_size = 1;
constexpr int maximum_window_size = 16384;
}

Output::Output(Server& owner, wlr_output& wlr_output)
    : server(owner), output(&wlr_output) {
}

Output::~Output() {
    server.remove_listener(frame);
    server.remove_listener(request_state);
    server.remove_listener(destroy);
    if (background != nullptr) {
        wlr_scene_node_destroy(&background->node);
        background = nullptr;
    }
}

Keyboard::Keyboard(Server& owner, wlr_keyboard& wlr_keyboard)
    : server(owner), keyboard(&wlr_keyboard) {
}

Keyboard::~Keyboard() {
    server.remove_listener(modifiers);
    server.remove_listener(key);
    server.remove_listener(destroy);
}

Toplevel::Toplevel(Server& owner, wlr_xdg_toplevel& xdg_toplevel)
    : server(owner), toplevel(&xdg_toplevel) {
}

Toplevel::~Toplevel() {
    server.remove_listener(map);
    server.remove_listener(unmap);
    server.remove_listener(commit);
    server.remove_listener(destroy);
    server.remove_listener(decoration_request_mode);
    server.remove_listener(decoration_destroy);
    server.remove_listener(request_move);
    server.remove_listener(request_resize);
    server.remove_listener(request_maximize);
    server.remove_listener(request_fullscreen);
    server.remove_listener(request_minimize);
}

Popup::Popup(Server& owner, wlr_xdg_popup& xdg_popup)
    : server(owner), popup(&xdg_popup) {
}

Popup::~Popup() {
    server.remove_listener(commit);
    server.remove_listener(destroy);
}

LayerSurface::LayerSurface(Server& owner, wlr_layer_surface_v1& wlr_layer_surface)
    : server(owner), layer_surface(&wlr_layer_surface) {
}

LayerSurface::~LayerSurface() {
    server.remove_listener(map);
    server.remove_listener(unmap);
    server.remove_listener(commit);
    server.remove_listener(destroy);
}

Server::~Server() {
    shutdown();
}

void Server::add_listener(wl_listener& listener, wl_signal& signal,
        wl_notify_func_t callback) {
    listener.notify = callback;
    wl_signal_add(&signal, &listener);
}

void Server::remove_listener(wl_listener& listener) {
    if (listener.link.prev != nullptr && listener.link.next != nullptr) {
        wl_list_remove(&listener.link);
        listener.link = {};
    }
}

bool Server::initialize() {
    display_ = wl_display_create();
    if (display_ == nullptr) {
        wlr_log(WLR_ERROR, "Cannot create Wayland display");
        return false;
    }

    backend_ = wlr_backend_autocreate(wl_display_get_event_loop(display_), nullptr);
    if (backend_ == nullptr) {
        wlr_log(WLR_ERROR, "Cannot create wlroots backend");
        return false;
    }
    renderer_ = wlr_renderer_autocreate(backend_);
    if (renderer_ == nullptr || !wlr_renderer_init_wl_display(renderer_, display_)) {
        wlr_log(WLR_ERROR, "Cannot initialize wlroots renderer");
        return false;
    }
    allocator_ = wlr_allocator_autocreate(backend_, renderer_);
    if (allocator_ == nullptr) {
        wlr_log(WLR_ERROR, "Cannot create wlroots allocator");
        return false;
    }

    if (wlr_compositor_create(display_, 6, renderer_) == nullptr ||
        wlr_subcompositor_create(display_) == nullptr ||
        wlr_data_device_manager_create(display_) == nullptr) {
        wlr_log(WLR_ERROR, "Cannot create core Wayland globals");
        return false;
    }

    output_layout_ = wlr_output_layout_create(display_);
    scene_ = wlr_scene_create();
    if (output_layout_ == nullptr || scene_ == nullptr) {
        wlr_log(WLR_ERROR, "Cannot create scene or output layout");
        return false;
    }
    background_tree_ = wlr_scene_tree_create(&scene_->tree);
    bottom_tree_ = wlr_scene_tree_create(&scene_->tree);
    window_tree_ = wlr_scene_tree_create(&scene_->tree);
    top_tree_ = wlr_scene_tree_create(&scene_->tree);
    overlay_tree_ = wlr_scene_tree_create(&scene_->tree);
    scene_layout_ = wlr_scene_attach_output_layout(scene_, output_layout_);
    if (background_tree_ == nullptr || bottom_tree_ == nullptr || window_tree_ == nullptr ||
        top_tree_ == nullptr || overlay_tree_ == nullptr || scene_layout_ == nullptr) {
        wlr_log(WLR_ERROR, "Cannot initialize scene graph");
        return false;
    }

    xdg_shell_ = wlr_xdg_shell_create(display_, 6);
    layer_shell_ = wlr_layer_shell_v1_create(display_, 4);
    xdg_decoration_manager_ = wlr_xdg_decoration_manager_v1_create(display_);
    xdg_output_manager_ = wlr_xdg_output_manager_v1_create(display_, output_layout_);
    cursor_ = wlr_cursor_create();
    cursor_manager_ = wlr_xcursor_manager_create(nullptr, 24);
    seat_ = wlr_seat_create(display_, "seat0");
    if (xdg_shell_ == nullptr || layer_shell_ == nullptr ||
        xdg_decoration_manager_ == nullptr || xdg_output_manager_ == nullptr ||
        cursor_ == nullptr || cursor_manager_ == nullptr || seat_ == nullptr) {
        wlr_log(WLR_ERROR, "Cannot create shell, decorations, cursor, or seat");
        return false;
    }

    wlr_cursor_attach_output_layout(cursor_, output_layout_);
    wlr_xcursor_manager_load(cursor_manager_, 1.0F);
    wlr_cursor_set_xcursor(cursor_, cursor_manager_, "default");

    add_listener(new_output_, backend_->events.new_output, &Server::server_new_output);
    add_listener(new_input_, backend_->events.new_input, &Server::server_new_input);
    add_listener(new_toplevel_, xdg_shell_->events.new_toplevel,
        &Server::server_new_toplevel);
    add_listener(new_decoration_, xdg_decoration_manager_->events.new_toplevel_decoration,
        &Server::server_new_decoration);
    add_listener(new_popup_, xdg_shell_->events.new_popup, &Server::server_new_popup);
    add_listener(new_layer_surface_, layer_shell_->events.new_surface,
        &Server::server_new_layer_surface);

    add_listener(cursor_motion_, cursor_->events.motion, &Server::cursor_motion);
    add_listener(cursor_motion_absolute_, cursor_->events.motion_absolute,
        &Server::cursor_motion_absolute);
    add_listener(cursor_button_, cursor_->events.button, &Server::cursor_button);
    add_listener(cursor_axis_, cursor_->events.axis, &Server::cursor_axis);
    add_listener(cursor_frame_, cursor_->events.frame, &Server::cursor_frame);
    add_listener(request_cursor_, seat_->events.request_set_cursor,
        &Server::seat_request_cursor);
    add_listener(pointer_focus_change_, seat_->pointer_state.events.focus_change,
        &Server::seat_pointer_focus_change);
    add_listener(request_selection_, seat_->events.request_set_selection,
        &Server::seat_request_selection);

    update_seat_capabilities();
    return true;
}

bool Server::start(std::string_view startup_command) {
    if (display_ == nullptr || backend_ == nullptr) {
        return false;
    }
    const char* socket = wl_display_add_socket_auto(display_);
    if (socket == nullptr) {
        wlr_log(WLR_ERROR, "Cannot create Wayland socket");
        return false;
    }
    if (::setenv("WAYLAND_DISPLAY", socket, 1) != 0) {
        wlr_log(WLR_ERROR, "Cannot set WAYLAND_DISPLAY: %s", std::strerror(errno));
        return false;
    }
    if (!ipc_.start(*display_, [this](std::string_view command) {
            return execute_command(command);
        })) {
        return false;
    }
    if (!wlr_backend_start(backend_)) {
        wlr_log(WLR_ERROR, "Cannot start wlroots backend");
        return false;
    }

    wlr_log(WLR_INFO, "GCWM running on WAYLAND_DISPLAY=%s", socket);
    if (!config_.status_bar.empty()) {
        spawn(config_.status_bar);
    }
    if (!startup_command.empty()) {
        spawn(startup_command);
    }
    arrange_all();
    return true;
}

void Server::run() {
    if (display_ != nullptr) {
        wl_display_run(display_);
    }
}

void Server::set_config(Config config) {
    config_ = std::move(config);
}

void Server::set_terminal(std::string terminal) {
    if (!terminal.empty()) {
        config_.terminal = std::move(terminal);
    }
}

void Server::shutdown() {
    end_interactive();
    ipc_.stop();
    remove_listener(new_output_);
    remove_listener(new_input_);
    remove_listener(new_toplevel_);
    remove_listener(new_decoration_);
    remove_listener(new_popup_);
    remove_listener(new_layer_surface_);
    remove_listener(cursor_motion_);
    remove_listener(cursor_motion_absolute_);
    remove_listener(cursor_button_);
    remove_listener(cursor_axis_);
    remove_listener(cursor_frame_);
    remove_listener(request_cursor_);
    remove_listener(pointer_focus_change_);
    remove_listener(request_selection_);

    if (display_ != nullptr) {
        wl_display_destroy_clients(display_);
    }
    popups_.clear();
    layer_surfaces_.clear();
    toplevels_.clear();
    keyboards_.clear();
    outputs_.clear();
    focused_ = nullptr;
    focused_layer_ = nullptr;
    fullscreen_ = nullptr;

    if (scene_ != nullptr) {
        wlr_scene_node_destroy(&scene_->tree.node);
        scene_ = nullptr;
    }
    if (cursor_manager_ != nullptr) {
        wlr_xcursor_manager_destroy(cursor_manager_);
        cursor_manager_ = nullptr;
    }
    if (cursor_ != nullptr) {
        wlr_cursor_destroy(cursor_);
        cursor_ = nullptr;
    }
    if (allocator_ != nullptr) {
        wlr_allocator_destroy(allocator_);
        allocator_ = nullptr;
    }
    if (renderer_ != nullptr) {
        wlr_renderer_destroy(renderer_);
        renderer_ = nullptr;
    }
    if (backend_ != nullptr) {
        wlr_backend_destroy(backend_);
        backend_ = nullptr;
    }
    if (display_ != nullptr) {
        wl_display_destroy(display_);
        display_ = nullptr;
    }
}

void Server::on_new_output(wlr_output& wlr_output) {
    if (!wlr_output_init_render(&wlr_output, allocator_, renderer_)) {
        wlr_log(WLR_ERROR, "Cannot initialize output rendering");
        return;
    }

    wlr_output_state state;
    wlr_output_state_init(&state);
    wlr_output_state_set_enabled(&state, true);
    if (wlr_output_mode* mode = wlr_output_preferred_mode(&wlr_output);
        mode != nullptr) {
        wlr_output_state_set_mode(&state, mode);
    }
    const bool committed = wlr_output_commit_state(&wlr_output, &state);
    wlr_output_state_finish(&state);
    if (!committed) {
        wlr_log(WLR_ERROR, "Cannot enable output %s", wlr_output.name);
        return;
    }

    auto output = std::make_unique<Output>(*this, wlr_output);
    Output& reference = *output;
    add_listener(reference.frame, wlr_output.events.frame, &Server::output_frame);
    add_listener(reference.request_state, wlr_output.events.request_state,
        &Server::output_request_state);
    add_listener(reference.destroy, wlr_output.events.destroy, &Server::output_destroy);

    reference.background = wlr_scene_rect_create(background_tree_, 1, 1,
        &config_.background.red);
    reference.master_ratio = config_.master_ratio;
    reference.scene_output = wlr_scene_output_create(scene_, &wlr_output);
    wlr_output_layout_output* layout_output =
        wlr_output_layout_add_auto(output_layout_, &wlr_output);
    if (reference.background == nullptr || reference.scene_output == nullptr ||
        layout_output == nullptr) {
        wlr_log(WLR_ERROR, "Cannot add output to scene layout");
        return;
    }
    wlr_scene_output_layout_add_output(scene_layout_, layout_output,
        reference.scene_output);
    outputs_.push_back(std::move(output));
    refresh_output(reference);
    arrange_all();
    wlr_log(WLR_INFO, "Output %s connected", wlr_output.name);
}

void Server::refresh_output(Output& output) {
    wlr_box box = {};
    wlr_output_layout_get_box(output_layout_, output.output, &box);
    if (box.width == 0 || box.height == 0) {
        wlr_output_effective_resolution(output.output, &box.width, &box.height);
    }
    if (output.background != nullptr) {
        wlr_scene_node_set_position(&output.background->node, box.x, box.y);
        wlr_scene_rect_set_size(output.background, std::max(0, box.width),
            std::max(0, box.height));
    }
}

void Server::on_output_destroy(Output& output) {
    const auto iterator = std::find_if(outputs_.begin(), outputs_.end(),
        [&output](const auto& candidate) { return candidate.get() == &output; });
    if (iterator == outputs_.end()) {
        return;
    }

    Output* replacement = nullptr;
    for (const auto& candidate : outputs_) {
        if (candidate.get() != &output) {
            replacement = candidate.get();
            break;
        }
    }
    const bool focus_removed = focused_ != nullptr && focused_->output == &output;
    if (fullscreen_ != nullptr && fullscreen_->output == &output) {
        set_fullscreen(*fullscreen_, false);
    }
    for (const auto& toplevel : toplevels_) {
        if (toplevel->output == &output) {
            toplevel->output = replacement;
            if (grabbed_ == toplevel.get()) {
                end_interactive();
            }
        }
    }
    if (focus_removed && focused_ != nullptr && (replacement == nullptr ||
            focused_->workspace != replacement->workspace)) {
        focus_toplevel(nullptr);
    }
    std::vector<wlr_layer_surface_v1*> orphaned_layers;
    for (const auto& layer_surface : layer_surfaces_) {
        if (layer_surface->output != &output) {
            continue;
        }
        if (replacement != nullptr) {
            layer_surface->output = replacement;
            layer_surface->layer_surface->output = replacement->output;
        } else {
            orphaned_layers.push_back(layer_surface->layer_surface);
        }
    }
    for (wlr_layer_surface_v1* layer_surface : orphaned_layers) {
        wlr_layer_surface_v1_destroy(layer_surface);
    }
    outputs_.erase(iterator);
    arrange_all();
    if (focused_ == nullptr && !outputs_.empty()) {
        const auto windows = mapped_windows(outputs_.front().get());
        if (!windows.empty()) {
            focus_toplevel(windows.front());
        }
    }
}

void Server::on_new_input(wlr_input_device& device) {
    switch (device.type) {
    case WLR_INPUT_DEVICE_KEYBOARD:
        add_keyboard(device);
        break;
    case WLR_INPUT_DEVICE_POINTER:
        wlr_cursor_attach_input_device(cursor_, &device);
        break;
    default:
        break;
    }
    update_seat_capabilities();
}

void Server::add_keyboard(wlr_input_device& device) {
    wlr_keyboard* wlr_keyboard = wlr_keyboard_from_input_device(&device);
    if (wlr_keyboard == nullptr) {
        return;
    }
    xkb_context* context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    if (context == nullptr) {
        wlr_log(WLR_ERROR, "Cannot create XKB context");
        return;
    }
    xkb_keymap* keymap = xkb_keymap_new_from_names(context, nullptr,
        XKB_KEYMAP_COMPILE_NO_FLAGS);
    if (keymap == nullptr) {
        wlr_log(WLR_ERROR, "Cannot create XKB keymap");
        xkb_context_unref(context);
        return;
    }
    wlr_keyboard_set_keymap(wlr_keyboard, keymap);
    xkb_keymap_unref(keymap);
    xkb_context_unref(context);
    wlr_keyboard_set_repeat_info(wlr_keyboard, 25, 600);

    auto keyboard = std::make_unique<Keyboard>(*this, *wlr_keyboard);
    add_listener(keyboard->modifiers, wlr_keyboard->events.modifiers,
        &Server::keyboard_modifiers);
    add_listener(keyboard->key, wlr_keyboard->events.key, &Server::keyboard_key);
    add_listener(keyboard->destroy, device.events.destroy, &Server::keyboard_destroy);
    wlr_seat_set_keyboard(seat_, wlr_keyboard);
    keyboards_.push_back(std::move(keyboard));
}

void Server::update_seat_capabilities() {
    std::uint32_t capabilities = WL_SEAT_CAPABILITY_POINTER;
    if (!keyboards_.empty()) {
        capabilities |= WL_SEAT_CAPABILITY_KEYBOARD;
    }
    wlr_seat_set_capabilities(seat_, capabilities);
}

bool Server::handle_keybinding(Keyboard& keyboard, xkb_keysym_t symbol,
        std::uint32_t modifiers) {
    const std::uint32_t relevant_modifiers = modifiers &
        (WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT | WLR_MODIFIER_CTRL | WLR_MODIFIER_LOGO);
    const xkb_keysym_t normalized_symbol = xkb_keysym_to_lower(symbol);
    const auto matches = [normalized_symbol, relevant_modifiers](const Hotkey& hotkey) {
        return xkb_keysym_to_lower(hotkey.symbol) == normalized_symbol &&
            hotkey.modifiers == relevant_modifiers;
    };

    if (matches(config_.hotkeys.terminal)) {
        spawn(config_.terminal);
    } else if (matches(config_.hotkeys.launcher)) {
        spawn(config_.launcher);
    } else if (matches(config_.hotkeys.close)) {
        close_focused();
    } else if (matches(config_.hotkeys.quit)) {
        wl_display_terminate(display_);
    } else if (matches(config_.hotkeys.focus_next)) {
        focus_next(1);
    } else if (matches(config_.hotkeys.focus_previous)) {
        focus_next(-1);
    } else if (matches(config_.hotkeys.focus_left)) {
        focus_direction(FocusDirection::left);
    } else if (matches(config_.hotkeys.focus_right)) {
        focus_direction(FocusDirection::right);
    } else if (matches(config_.hotkeys.focus_up)) {
        focus_direction(FocusDirection::up);
    } else if (matches(config_.hotkeys.focus_down)) {
        focus_direction(FocusDirection::down);
    } else if (matches(config_.hotkeys.master_decrease)) {
        adjust_master(-0.05);
    } else if (matches(config_.hotkeys.master_increase)) {
        adjust_master(0.05);
    } else if (matches(config_.hotkeys.swap_previous)) {
        swap_focused(-1);
    } else if (matches(config_.hotkeys.swap_next)) {
        swap_focused(1);
    } else if (matches(config_.hotkeys.height_decrease)) {
        if (focused_ != nullptr && focused_->floating) {
            resize_focused_by(0, -floating_resize_step);
        } else {
            adjust_stack(-stack_resize_step);
        }
    } else if (matches(config_.hotkeys.height_increase)) {
        if (focused_ != nullptr && focused_->floating) {
            resize_focused_by(0, floating_resize_step);
        } else {
            adjust_stack(stack_resize_step);
        }
    } else if (matches(config_.hotkeys.width_decrease)) {
        if (focused_ != nullptr && focused_->floating) {
            resize_focused_by(-floating_resize_step, 0);
        }
    } else if (matches(config_.hotkeys.width_increase)) {
        if (focused_ != nullptr && focused_->floating) {
            resize_focused_by(floating_resize_step, 0);
        }
    } else if (matches(config_.hotkeys.promote)) {
        promote_focused();
    } else if (matches(config_.hotkeys.floating)) {
        toggle_floating();
    } else if (matches(config_.hotkeys.fullscreen)) {
        if (focused_ != nullptr) {
            set_fullscreen(*focused_, !focused_->fullscreen);
        }
    } else {
        for (std::size_t index = 0; index < config_.hotkeys.workspaces.size(); ++index) {
            if (matches(config_.hotkeys.workspaces[index])) {
                switch_workspace(static_cast<int>(index + 1));
                return true;
            }
            if (matches(config_.hotkeys.move_to_workspace[index])) {
                move_focused_to_workspace(static_cast<int>(index + 1));
                return true;
            }
        }
        (void)keyboard;
        return false;
    }
    return true;
}

void Server::process_cursor_motion(std::uint32_t time_msec) {
    if (cursor_mode_ != CursorMode::passthrough) {
        process_interactive_motion();
        return;
    }
    double surface_x = 0.0;
    double surface_y = 0.0;
    wlr_surface* surface = nullptr;
    Toplevel* toplevel = toplevel_at(cursor_->x, cursor_->y, &surface,
        &surface_x, &surface_y);
    if (toplevel == nullptr) {
        wlr_cursor_set_xcursor(cursor_, cursor_manager_, "default");
    }
    if (surface != nullptr) {
        wlr_seat_pointer_notify_enter(seat_, surface, surface_x, surface_y);
        wlr_seat_pointer_notify_motion(seat_, time_msec, surface_x, surface_y);
    } else {
        wlr_seat_pointer_clear_focus(seat_);
    }
}

Toplevel* Server::toplevel_at(double layout_x, double layout_y,
        wlr_surface** surface, double* surface_x, double* surface_y) {
    wlr_scene_node* node = wlr_scene_node_at(&scene_->tree.node, layout_x,
        layout_y, surface_x, surface_y);
    if (node == nullptr || node->type != WLR_SCENE_NODE_BUFFER) {
        return nullptr;
    }
    wlr_scene_buffer* buffer = wlr_scene_buffer_from_node(node);
    wlr_scene_surface* scene_surface = wlr_scene_surface_try_from_buffer(buffer);
    if (scene_surface == nullptr) {
        return nullptr;
    }
    *surface = scene_surface->surface;

    wlr_scene_tree* tree = node->parent;
    while (tree != nullptr && tree->node.data == nullptr) {
        tree = tree->node.parent;
    }
    return tree == nullptr ? nullptr : static_cast<Toplevel*>(tree->node.data);
}

Output* Server::output_at_cursor() {
    wlr_output* wlr_output = output_layout_ == nullptr ? nullptr :
        wlr_output_layout_output_at(output_layout_, cursor_->x, cursor_->y);
    for (const auto& output : outputs_) {
        if (output->output == wlr_output) {
            return output.get();
        }
    }
    return outputs_.empty() ? nullptr : outputs_.front().get();
}

Output* Server::output_for_focus() {
    return focused_ != nullptr && focused_->output != nullptr ?
        focused_->output : output_at_cursor();
}

std::vector<Toplevel*> Server::mapped_windows(Output* output) const {
    std::vector<Toplevel*> windows;
    if (output == nullptr) {
        return windows;
    }
    for (const auto& toplevel : toplevels_) {
        if (toplevel->mapped && toplevel->output == output &&
            toplevel->workspace == output->workspace) {
            windows.push_back(toplevel.get());
        }
    }
    return windows;
}

void Server::focus_toplevel(Toplevel* toplevel) {
    if (toplevel != nullptr && (!toplevel->mapped || toplevel->output == nullptr ||
            toplevel->workspace != toplevel->output->workspace)) {
        return;
    }
    if (focused_layer_ != nullptr) {
        focused_layer_ = nullptr;
    } else if (focused_ == toplevel) {
        return;
    }
    Toplevel* previous = focused_;
    if (previous != nullptr) {
        wlr_xdg_toplevel_set_activated(previous->toplevel, false);
    }
    focused_ = toplevel;
    if (previous != nullptr) {
        update_decoration(*previous);
    }
    if (focused_ == nullptr) {
        wlr_seat_keyboard_clear_focus(seat_);
        return;
    }

    update_decoration(*focused_);
    wlr_scene_node_raise_to_top(&focused_->scene_tree->node);
    wlr_xdg_toplevel_set_activated(focused_->toplevel, true);
    wlr_keyboard* keyboard = wlr_seat_get_keyboard(seat_);
    wlr_surface* surface = focused_->toplevel->base->surface;
    if (keyboard != nullptr) {
        wlr_seat_keyboard_notify_enter(seat_, surface, keyboard->keycodes,
            keyboard->num_keycodes, &keyboard->modifiers);
    } else {
        wlr_seat_keyboard_notify_enter(seat_, surface, nullptr, 0, nullptr);
    }
}

void Server::focus_next(int direction) {
    if (fullscreen_ != nullptr || direction == 0) {
        return;
    }
    const auto windows = mapped_windows(output_for_focus());
    if (windows.empty()) {
        focus_toplevel(nullptr);
        return;
    }
    const auto current = std::find(windows.begin(), windows.end(), focused_);
    if (current == windows.end()) {
        focus_toplevel(windows.front());
        return;
    }
    const auto size = static_cast<std::ptrdiff_t>(windows.size());
    const auto index = std::distance(windows.begin(), current);
    const auto next = (index + direction + size) % size;
    focus_toplevel(windows[static_cast<std::size_t>(next)]);
}

void Server::focus_direction(FocusDirection direction) {
    if (fullscreen_ != nullptr) {
        return;
    }
    if (focused_ == nullptr || !focused_->mapped) {
        const auto windows = mapped_windows(output_for_focus());
        if (!windows.empty()) {
            focus_toplevel(windows.front());
        }
        return;
    }

    const auto center = [](Toplevel& toplevel) {
        int node_x = 0;
        int node_y = 0;
        wlr_scene_node_coords(&toplevel.scene_tree->node, &node_x, &node_y);
        const wlr_box& geometry = toplevel.toplevel->base->geometry;
        return std::pair<long long, long long>{
            2LL * node_x + geometry.width,
            2LL * node_y + geometry.height,
        };
    };
    const auto [origin_x, origin_y] = center(*focused_);
    Toplevel* best = nullptr;
    long long best_score = 0;
    for (const auto& toplevel : toplevels_) {
        if (toplevel.get() == focused_ || !toplevel->mapped || toplevel->output == nullptr ||
            toplevel->workspace != toplevel->output->workspace) {
            continue;
        }
        const auto [candidate_x, candidate_y] = center(*toplevel);
        const long long delta_x = candidate_x - origin_x;
        const long long delta_y = candidate_y - origin_y;
        const bool horizontal = direction == FocusDirection::left ||
            direction == FocusDirection::right;
        const long long primary = direction == FocusDirection::left ? -delta_x :
            direction == FocusDirection::right ? delta_x :
            direction == FocusDirection::up ? -delta_y : delta_y;
        if (primary <= 0) {
            continue;
        }
        const long long cross = horizontal ? delta_y : delta_x;
        const long long score = primary * primary + 4 * cross * cross;
        if (best == nullptr || score < best_score) {
            best = toplevel.get();
            best_score = score;
        }
    }
    if (best != nullptr) {
        focus_toplevel(best);
    }
}

void Server::close_focused() {
    if (focused_ != nullptr) {
        wlr_xdg_toplevel_send_close(focused_->toplevel);
    }
}

void Server::switch_workspace(int workspace) {
    Output* output = output_for_focus();
    if (output == nullptr || workspace < 1 || workspace > workspace_count ||
        output->workspace == workspace) {
        return;
    }
    end_interactive();
    if (fullscreen_ != nullptr && fullscreen_->output == output) {
        set_fullscreen(*fullscreen_, false);
    }
    output->workspace = workspace;
    arrange_all();
    process_cursor_motion(0);
    const auto windows = mapped_windows(output);
    focus_toplevel(windows.empty() ? nullptr : windows.front());
}

void Server::move_focused_to_workspace(int workspace) {
    if (focused_ == nullptr || !focused_->mapped || focused_->output == nullptr ||
        workspace < 1 || workspace > workspace_count ||
        focused_->workspace == workspace) {
        return;
    }
    Toplevel* moved = focused_;
    Output* output = moved->output;
    end_interactive();
    if (moved->fullscreen) {
        set_fullscreen(*moved, false);
    }
    focus_toplevel(nullptr);
    moved->workspace = workspace;
    arrange_all();
    process_cursor_motion(0);
    const auto windows = mapped_windows(output);
    focus_toplevel(windows.empty() ? nullptr : windows.front());
}

void Server::promote_focused() {
    if (focused_ == nullptr || focused_->output == nullptr || focused_->floating) {
        return;
    }
    const auto mapped = mapped_windows(focused_->output);
    std::vector<Toplevel*> windows;
    for (Toplevel* window : mapped) {
        if (!window->floating) {
            windows.push_back(window);
        }
    }
    if (windows.size() < 2 || windows.front() == focused_) {
        return;
    }
    const auto master = std::find_if(toplevels_.begin(), toplevels_.end(),
        [&windows](const auto& item) { return item.get() == windows.front(); });
    const auto focused = std::find_if(toplevels_.begin(), toplevels_.end(),
        [this](const auto& item) { return item.get() == focused_; });
    if (master != toplevels_.end() && focused != toplevels_.end()) {
        std::iter_swap(master, focused);
        arrange_output(*focused_->output);
    }
}

void Server::swap_focused(int direction) {
    if (focused_ == nullptr || focused_->output == nullptr || focused_->floating ||
        fullscreen_ != nullptr || direction == 0) {
        return;
    }
    std::vector<Toplevel*> windows;
    for (Toplevel* window : mapped_windows(focused_->output)) {
        if (!window->floating) {
            windows.push_back(window);
        }
    }
    const auto current = std::find(windows.begin(), windows.end(), focused_);
    if (current == windows.end()) {
        return;
    }
    const auto index = std::distance(windows.begin(), current);
    const auto target_index = index + direction;
    if (target_index < 0 || target_index >= static_cast<std::ptrdiff_t>(windows.size())) {
        return;
    }
    const auto first = std::find_if(toplevels_.begin(), toplevels_.end(),
        [current](const auto& item) { return item.get() == *current; });
    const auto target = std::find_if(toplevels_.begin(), toplevels_.end(),
        [&windows, target_index](const auto& item) {
            return item.get() == windows[static_cast<std::size_t>(target_index)];
        });
    if (first != toplevels_.end() && target != toplevels_.end()) {
        std::iter_swap(first, target);
        arrange_output(*focused_->output);
    }
}

void Server::adjust_master(double delta) {
    Output* output = output_for_focus();
    if (output == nullptr) {
        return;
    }
    output->master_ratio = std::clamp(output->master_ratio + delta,
        minimum_master_ratio, maximum_master_ratio);
    arrange_output(*output);
}

void Server::adjust_stack(double delta) {
    if (focused_ == nullptr || focused_->output == nullptr || focused_->floating ||
        fullscreen_ != nullptr) {
        return;
    }
    std::vector<Toplevel*> windows;
    for (Toplevel* window : mapped_windows(focused_->output)) {
        if (!window->floating) {
            windows.push_back(window);
        }
    }
    const auto current = std::find(windows.begin(), windows.end(), focused_);
    if (current == windows.begin() || current == windows.end() || windows.size() < 3) {
        return;
    }
    focused_->stack_weight = std::clamp(focused_->stack_weight + delta,
        minimum_stack_weight, maximum_stack_weight);
    arrange_output(*focused_->output);
}

void Server::set_fullscreen(Toplevel& toplevel, bool enabled) {
    if (!toplevel.mapped || toplevel.fullscreen == enabled ||
        (enabled && (toplevel.output == nullptr ||
            toplevel.workspace != toplevel.output->workspace))) {
        return;
    }
    if (enabled && fullscreen_ != nullptr && fullscreen_ != &toplevel) {
        fullscreen_->fullscreen = false;
        wlr_xdg_toplevel_set_fullscreen(fullscreen_->toplevel, false);
    }
    toplevel.fullscreen = enabled;
    fullscreen_ = enabled ? &toplevel : nullptr;
    wlr_xdg_toplevel_set_fullscreen(toplevel.toplevel, enabled);
    if (enabled) {
        focus_toplevel(&toplevel);
    }
    arrange_all();
}

void Server::make_floating(Toplevel& toplevel, bool centered) {
    if (!toplevel.mapped || toplevel.output == nullptr) {
        return;
    }
    if (toplevel.fullscreen) {
        set_fullscreen(toplevel, false);
    }
    if (!toplevel.floating) {
        const wlr_box& geometry = toplevel.toplevel->base->geometry;
        toplevel.floating_width = std::clamp(geometry.width,
            minimum_window_size, maximum_window_size);
        toplevel.floating_height = std::clamp(geometry.height,
            minimum_window_size, maximum_window_size);
        toplevel.floating_x = toplevel.layout_x;
        toplevel.floating_y = toplevel.layout_y;
        toplevel.floating_positioned = toplevel.positioned;
        toplevel.floating = true;
        wlr_xdg_toplevel_set_tiled(toplevel.toplevel, 0);
    }
    if (centered) {
        toplevel.floating_positioned = false;
    }
    focus_toplevel(&toplevel);
}

void Server::toggle_floating() {
    if (focused_ == nullptr || !focused_->mapped || focused_->output == nullptr) {
        return;
    }
    if (focused_->floating) {
        tile_focused();
        return;
    }
    make_floating(*focused_, false);
    arrange_all();
}

void Server::resize_focused(int width, int height) {
    if (focused_ == nullptr || !focused_->mapped || focused_->output == nullptr) {
        return;
    }
    make_floating(*focused_, true);
    focused_->floating_width = width;
    focused_->floating_height = height;
    arrange_all();
}

void Server::resize_focused_by(int delta_width, int delta_height) {
    if (focused_ == nullptr || !focused_->mapped || focused_->output == nullptr) {
        return;
    }
    make_floating(*focused_, false);
    focused_->floating_width = std::clamp(focused_->floating_width + delta_width,
        minimum_window_size, maximum_window_size);
    focused_->floating_height = std::clamp(focused_->floating_height + delta_height,
        minimum_window_size, maximum_window_size);
    arrange_all();
}

void Server::tile_focused() {
    if (focused_ == nullptr || !focused_->floating) {
        return;
    }
    if (grabbed_ == focused_) {
        end_interactive();
    }
    focused_->floating = false;
    wlr_xdg_toplevel_set_tiled(focused_->toplevel,
        WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT);
    arrange_all();
}

void Server::begin_interactive_move(Toplevel& toplevel, bool client_request) {
    if (!toplevel.mapped || toplevel.output == nullptr || toplevel.fullscreen ||
        toplevel.workspace != toplevel.output->workspace) {
        return;
    }
    make_floating(toplevel, false);
    cursor_mode_ = CursorMode::move;
    grabbed_ = &toplevel;
    resize_edges_ = 0;
    grab_from_client_ = client_request;
    grab_cursor_x_ = cursor_->x;
    grab_cursor_y_ = cursor_->y;
    grab_x_ = toplevel.floating_x;
    grab_y_ = toplevel.floating_y;
    grab_width_ = toplevel.floating_width;
    grab_height_ = toplevel.floating_height;
    wlr_cursor_set_xcursor(cursor_, cursor_manager_, "move");
    arrange_all();
}

void Server::begin_interactive_resize(Toplevel& toplevel, std::uint32_t edges,
        bool client_request) {
    if (!toplevel.mapped || toplevel.output == nullptr || toplevel.fullscreen ||
        toplevel.workspace != toplevel.output->workspace) {
        return;
    }
    make_floating(toplevel, false);
    cursor_mode_ = CursorMode::resize;
    grabbed_ = &toplevel;
    resize_edges_ = edges;
    grab_from_client_ = client_request;
    grab_cursor_x_ = cursor_->x;
    grab_cursor_y_ = cursor_->y;
    grab_x_ = toplevel.floating_x;
    grab_y_ = toplevel.floating_y;
    grab_width_ = toplevel.floating_width;
    grab_height_ = toplevel.floating_height;

    const bool top = (edges & WLR_EDGE_TOP) != 0;
    const bool bottom = (edges & WLR_EDGE_BOTTOM) != 0;
    const bool left = (edges & WLR_EDGE_LEFT) != 0;
    const bool right = (edges & WLR_EDGE_RIGHT) != 0;
    const char* cursor_name = right ? bottom ? "se-resize" : top ? "ne-resize" : "e-resize" :
        left ? bottom ? "sw-resize" : top ? "nw-resize" : "w-resize" :
        bottom ? "s-resize" : top ? "n-resize" : "default";
    wlr_cursor_set_xcursor(cursor_, cursor_manager_, cursor_name);
    arrange_all();
}

void Server::begin_interactive_stack_resize(Toplevel& toplevel) {
    if (!toplevel.mapped || toplevel.output == nullptr || toplevel.floating ||
        fullscreen_ != nullptr) {
        return;
    }
    std::vector<Toplevel*> windows;
    for (Toplevel* window : mapped_windows(toplevel.output)) {
        if (!window->floating) {
            windows.push_back(window);
        }
    }
    const auto current = std::find(windows.begin(), windows.end(), &toplevel);
    if (current == windows.begin() || current == windows.end() || windows.size() < 3) {
        return;
    }

    double total_weight = 0.0;
    int available_height = 0;
    for (std::size_t index = 1; index < windows.size(); ++index) {
        total_weight += windows[index]->stack_weight;
        available_height += std::max(1,
            windows[index]->toplevel->base->geometry.height + 2 * config_.border_width);
    }
    if (available_height <= 0) {
        return;
    }
    focus_toplevel(&toplevel);
    cursor_mode_ = CursorMode::stack_resize;
    grabbed_ = &toplevel;
    resize_edges_ = 0;
    grab_from_client_ = false;
    grab_stack_weight_ = toplevel.stack_weight;
    grab_stack_total_weight_ = total_weight;
    grab_stack_available_height_ = available_height;
    grab_cursor_x_ = cursor_->x;
    grab_cursor_y_ = cursor_->y;
    wlr_cursor_set_xcursor(cursor_, cursor_manager_, "s-resize");
}

void Server::process_interactive_motion() {
    if (grabbed_ == nullptr || !grabbed_->mapped || grabbed_->output == nullptr) {
        end_interactive();
        return;
    }
    const int delta_x = static_cast<int>(std::lround(cursor_->x - grab_cursor_x_));
    const int delta_y = static_cast<int>(std::lround(cursor_->y - grab_cursor_y_));
    if (cursor_mode_ == CursorMode::move) {
        grabbed_->floating_x = grab_x_ + delta_x;
        grabbed_->floating_y = grab_y_ + delta_y;
        grabbed_->floating_positioned = true;
    } else if (cursor_mode_ == CursorMode::resize) {
        int width = grab_width_;
        int height = grab_height_;
        if ((resize_edges_ & WLR_EDGE_RIGHT) != 0) {
            width += delta_x;
        } else if ((resize_edges_ & WLR_EDGE_LEFT) != 0) {
            width -= delta_x;
        }
        if ((resize_edges_ & WLR_EDGE_BOTTOM) != 0) {
            height += delta_y;
        } else if ((resize_edges_ & WLR_EDGE_TOP) != 0) {
            height -= delta_y;
        }
        width = std::clamp(width, minimum_window_size, maximum_window_size);
        height = std::clamp(height, minimum_window_size, maximum_window_size);
        grabbed_->floating_width = width;
        grabbed_->floating_height = height;
        grabbed_->floating_x = (resize_edges_ & WLR_EDGE_LEFT) != 0 ?
            grab_x_ + grab_width_ - width : grab_x_;
        grabbed_->floating_y = (resize_edges_ & WLR_EDGE_TOP) != 0 ?
            grab_y_ + grab_height_ - height : grab_y_;
        grabbed_->floating_positioned = true;
    } else if (cursor_mode_ == CursorMode::stack_resize) {
        const double weight_delta = delta_y * grab_stack_total_weight_ /
            grab_stack_available_height_;
        grabbed_->stack_weight = std::clamp(grab_stack_weight_ + weight_delta,
            minimum_stack_weight, maximum_stack_weight);
    }
    arrange_output(*grabbed_->output);
}

void Server::end_interactive() {
    cursor_mode_ = CursorMode::passthrough;
    grabbed_ = nullptr;
    resize_edges_ = 0;
    grab_from_client_ = false;
    grab_stack_weight_ = 0.0;
    grab_stack_total_weight_ = 0.0;
    grab_stack_available_height_ = 0;
    if (cursor_ != nullptr && cursor_manager_ != nullptr) {
        wlr_cursor_set_xcursor(cursor_, cursor_manager_, "default");
    }
}

void Server::position_toplevel(Toplevel& toplevel, int x, int y) {
    toplevel.layout_x = x;
    toplevel.layout_y = y;
    toplevel.positioned = true;
    update_decoration(toplevel);
}

void Server::update_decoration(Toplevel& toplevel) {
    const wlr_box& geometry = toplevel.toplevel->base->geometry;
    if (toplevel.positioned) {
        wlr_scene_node_set_position(&toplevel.scene_tree->node,
            toplevel.layout_x, toplevel.layout_y);
    }
    const int width = std::max(0, geometry.width);
    const int height = std::max(0, geometry.height);
    const int border = config_.border_width;
    const Color& color = &toplevel == focused_ ? config_.accent : config_.inactive_border;
    const bool enabled = !toplevel.fullscreen && border > 0 && width > 0 && height > 0;
    const std::array positions = {
        std::array{-border, -border, width + 2 * border, border},
        std::array{-border, height, width + 2 * border, border},
        std::array{-border, 0, border, height},
        std::array{width, 0, border, height},
    };
    for (std::size_t index = 0; index < toplevel.borders.size(); ++index) {
        wlr_scene_rect* rectangle = toplevel.borders[index];
        if (rectangle == nullptr) {
            continue;
        }
        wlr_scene_node_set_enabled(&rectangle->node, enabled);
        wlr_scene_node_set_position(&rectangle->node, positions[index][0], positions[index][1]);
        wlr_scene_rect_set_size(rectangle, positions[index][2], positions[index][3]);
        wlr_scene_rect_set_color(rectangle, &color.red);
    }
}

wlr_box Server::arrange_layers(Output& output, const wlr_box& full_area) {
    wlr_box usable_area = full_area;
    const bool fullscreen = fullscreen_ != nullptr && fullscreen_->mapped &&
        fullscreen_->output == &output;
    const std::array layers = {
        ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND,
        ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP,
        ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
    };
    for (const auto layer : layers) {
        for (const auto& candidate : layer_surfaces_) {
            LayerSurface& layer_surface = *candidate;
            wlr_layer_surface_v1& surface = *layer_surface.layer_surface;
            if (layer_surface.output != &output || !surface.initialized ||
                surface.current.layer != layer) {
                continue;
            }
            const bool visible = layer_surface.mapped && (!fullscreen ||
                layer == ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY);
            wlr_scene_node_set_enabled(&layer_surface.scene_layer_surface->tree->node, visible);
            if (!visible && surface.configured) {
                continue;
            }
            wlr_scene_tree* parent = layer == ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND ?
                background_tree_ : layer == ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM ? bottom_tree_ :
                layer == ZWLR_LAYER_SHELL_V1_LAYER_TOP ? top_tree_ : overlay_tree_;
            if (layer_surface.scene_layer_surface->tree->node.parent != parent) {
                wlr_scene_node_reparent(&layer_surface.scene_layer_surface->tree->node, parent);
            }
            wlr_scene_layer_surface_v1_configure(layer_surface.scene_layer_surface,
                &full_area, &usable_area);
        }
    }
    return usable_area;
}

void Server::arrange_output(Output& output) {
    const auto all_windows = mapped_windows(&output);
    std::vector<Toplevel*> windows;
    for (Toplevel* window : all_windows) {
        if (!window->floating) {
            windows.push_back(window);
        }
    }
    const int gap = config_.gaps;
    wlr_box full_area = {};
    wlr_output_layout_get_box(output_layout_, output.output, &full_area);
    const wlr_box box = arrange_layers(output, full_area);
    const auto configure = [this](Toplevel& window, int x, int y, int width, int height,
            bool bordered) {
        const int border = bordered ? config_.border_width : 0;
        wlr_xdg_toplevel_set_size(window.toplevel,
            std::max(1, width - 2 * border), std::max(1, height - 2 * border));
        position_toplevel(window, x + border, y + border);
    };

    if (fullscreen_ != nullptr && fullscreen_->mapped &&
        fullscreen_->output == &output) {
        for (Toplevel* window : all_windows) {
            const bool selected = window == fullscreen_;
            wlr_scene_node_set_enabled(&window->scene_tree->node, selected);
            if (selected) {
                configure(*window, full_area.x, full_area.y,
                    full_area.width, full_area.height, false);
                wlr_scene_node_raise_to_top(&window->scene_tree->node);
            }
        }
        return;
    }

    for (Toplevel* window : all_windows) {
        if (!window->floating) {
            continue;
        }
        wlr_scene_node_set_enabled(&window->scene_tree->node, true);
        if (!window->floating_positioned) {
            const int border = config_.border_width;
            const int decorated_width = window->floating_width + 2 * border;
            const int decorated_height = window->floating_height + 2 * border;
            window->floating_x = box.x + (box.width - decorated_width) / 2 + border;
            window->floating_y = box.y + (box.height - decorated_height) / 2 + border;
            window->floating_positioned = true;
        }
        configure(*window, window->floating_x, window->floating_y,
            window->floating_width, window->floating_height, false);
    }

    if (windows.empty()) {
        return;
    }
    const int total_height = std::max(1, box.height - 2 * gap);
    if (windows.size() == 1) {
        Toplevel& window = *windows.front();
        wlr_scene_node_set_enabled(&window.scene_tree->node, true);
        configure(window, box.x + gap, box.y + gap,
            std::max(1, box.width - 2 * gap), total_height, true);
        return;
    }

    const int usable_width = std::max(2, box.width - 3 * gap);
    int master_width = static_cast<int>(usable_width * output.master_ratio);
    master_width = std::clamp(master_width, 1, usable_width - 1);
    const int stack_width = usable_width - master_width;

    Toplevel& master = *windows.front();
    wlr_scene_node_set_enabled(&master.scene_tree->node, true);
    configure(master, box.x + gap, box.y + gap, master_width, total_height, true);

    const int stack_x = box.x + 2 * gap + master_width;
    const int stack_bottom = box.y + gap + total_height;
    double remaining_weight = 0.0;
    for (std::size_t index = 1; index < windows.size(); ++index) {
        remaining_weight += windows[index]->stack_weight;
    }
    int y = box.y + gap;
    for (std::size_t index = 1; index < windows.size(); ++index) {
        Toplevel& window = *windows[index];
        const std::size_t remaining = windows.size() - index;
        const int remaining_gaps = static_cast<int>(remaining - 1) * gap;
        const int available_height = std::max(static_cast<int>(remaining),
            stack_bottom - y - remaining_gaps);
        int height = available_height;
        if (remaining > 1) {
            const int maximum_height = available_height - static_cast<int>(remaining) + 1;
            height = std::clamp(static_cast<int>(
                    available_height * window.stack_weight / remaining_weight),
                1, maximum_height);
        }
        wlr_scene_node_set_enabled(&window.scene_tree->node, true);
        configure(window, stack_x, y, stack_width, height, true);
        y += height + gap;
        remaining_weight -= window.stack_weight;
    }
}

void Server::arrange_all() {
    for (const auto& output : outputs_) {
        refresh_output(*output);
        arrange_output(*output);
    }
    for (const auto& toplevel : toplevels_) {
        if (toplevel->mapped && (toplevel->output == nullptr ||
                toplevel->workspace != toplevel->output->workspace)) {
            wlr_scene_node_set_enabled(&toplevel->scene_tree->node, false);
        }
    }
}

void Server::spawn(std::string_view command) {
    if (command.empty()) {
        return;
    }
    const std::string owned_command(command);
    const pid_t child = ::fork();
    if (child < 0) {
        wlr_log(WLR_ERROR, "Cannot spawn command: %s", std::strerror(errno));
        return;
    }
    if (child == 0) {
        const pid_t grandchild = ::fork();
        if (grandchild == 0) {
            ::execl("/bin/sh", "/bin/sh", "-c", owned_command.c_str(),
                static_cast<char*>(nullptr));
            _exit(127);
        }
        _exit(grandchild < 0 ? 127 : 0);
    }
    while (::waitpid(child, nullptr, 0) < 0 && errno == EINTR) {
    }
}

std::string Server::execute_command(std::string_view command) {
    while (!command.empty() && (command.back() == '\n' || command.back() == '\r' ||
            command.back() == ' ' || command.back() == '\t')) {
        command.remove_suffix(1);
    }
    while (!command.empty() && (command.front() == ' ' || command.front() == '\t')) {
        command.remove_prefix(1);
    }

    if (command == "status") {
        std::size_t mapped = 0;
        for (const auto& toplevel : toplevels_) {
            mapped += toplevel->mapped ? 1U : 0U;
        }
        std::string title = focused_ != nullptr && focused_->toplevel->title != nullptr ?
            focused_->toplevel->title : "";
        std::replace(title.begin(), title.end(), '\n', ' ');
        Output* status_output = output_for_focus();
        const int workspace = status_output != nullptr ? status_output->workspace : 0;
        return "ok outputs=" + std::to_string(outputs_.size()) +
            " windows=" + std::to_string(mapped) + " workspace=" +
            std::to_string(workspace) + " focused=" + title;
    }
    if (command.starts_with("workspace ")) {
        std::istringstream arguments{std::string(command.substr(10))};
        int workspace = 0;
        std::string extra;
        if (!(arguments >> workspace) || arguments >> extra ||
            workspace < 1 || workspace > workspace_count) {
            return "error usage: workspace NUMBER (1-9)";
        }
        if (outputs_.empty()) {
            return "error no output";
        }
        switch_workspace(workspace);
    } else if (command.starts_with("move-to-workspace ")) {
        std::istringstream arguments{std::string(command.substr(18))};
        int workspace = 0;
        std::string extra;
        if (!(arguments >> workspace) || arguments >> extra ||
            workspace < 1 || workspace > workspace_count) {
            return "error usage: move-to-workspace NUMBER (1-9)";
        }
        if (focused_ == nullptr || !focused_->mapped || focused_->output == nullptr) {
            return "error no focused window";
        }
        move_focused_to_workspace(workspace);
    } else if (command.starts_with("resize ")) {
        std::istringstream arguments{std::string(command.substr(7))};
        int width = 0;
        int height = 0;
        std::string extra;
        if (!(arguments >> width >> height) || arguments >> extra ||
            width < 1 || height < 1 || width > 16384 || height > 16384) {
            return "error usage: resize WIDTH HEIGHT (1-16384)";
        }
        if (focused_ == nullptr || !focused_->mapped || focused_->output == nullptr) {
            return "error no focused window";
        }
        resize_focused(width, height);
    } else if (command.starts_with("resize-by ")) {
        std::istringstream arguments{std::string(command.substr(10))};
        int delta_width = 0;
        int delta_height = 0;
        std::string extra;
        if (!(arguments >> delta_width >> delta_height) || arguments >> extra ||
            delta_width < -maximum_window_size || delta_width > maximum_window_size ||
            delta_height < -maximum_window_size || delta_height > maximum_window_size) {
            return "error usage: resize-by DELTA_WIDTH DELTA_HEIGHT (-16384-16384)";
        }
        if (focused_ == nullptr || !focused_->mapped || focused_->output == nullptr) {
            return "error no focused window";
        }
        resize_focused_by(delta_width, delta_height);
    } else if (command == "float") {
        toggle_floating();
    } else if (command == "tile") {
        tile_focused();
    } else if (command == "launcher") {
        spawn(config_.launcher);
    } else if (command == "focus-next") {
        focus_next(1);
    } else if (command == "focus-prev") {
        focus_next(-1);
    } else if (command == "focus-left") {
        focus_direction(FocusDirection::left);
    } else if (command == "focus-right") {
        focus_direction(FocusDirection::right);
    } else if (command == "focus-up") {
        focus_direction(FocusDirection::up);
    } else if (command == "focus-down") {
        focus_direction(FocusDirection::down);
    } else if (command == "promote") {
        promote_focused();
    } else if (command == "swap-next") {
        swap_focused(1);
    } else if (command == "swap-prev") {
        swap_focused(-1);
    } else if (command == "stack-increase") {
        adjust_stack(stack_resize_step);
    } else if (command == "stack-decrease") {
        adjust_stack(-stack_resize_step);
    } else if (command == "close") {
        close_focused();
    } else if (command == "fullscreen") {
        if (focused_ != nullptr) {
            set_fullscreen(*focused_, !focused_->fullscreen);
        }
    } else if (command == "master-increase") {
        adjust_master(0.05);
    } else if (command == "master-decrease") {
        adjust_master(-0.05);
    } else if (command == "quit") {
        wl_display_terminate(display_);
    } else if (command == "help") {
        return "ok status workspace move-to-workspace resize resize-by float tile swap-next "
            "swap-prev stack-increase stack-decrease launcher focus-next focus-prev "
            "focus-left focus-right "
            "focus-up focus-down promote close fullscreen master-increase "
            "master-decrease quit help";
    } else {
        return "error unknown command";
    }
    return "ok";
}

void Server::on_new_toplevel(wlr_xdg_toplevel& xdg_toplevel) {
    auto toplevel = std::make_unique<Toplevel>(*this, xdg_toplevel);
    toplevel->scene_tree = wlr_scene_xdg_surface_create(window_tree_,
        xdg_toplevel.base);
    if (toplevel->scene_tree == nullptr) {
        wlr_log(WLR_ERROR, "Cannot create scene tree for xdg-toplevel");
        return;
    }
    toplevel->scene_tree->node.data = toplevel.get();
    xdg_toplevel.base->data = toplevel->scene_tree;
    wlr_scene_node_set_enabled(&toplevel->scene_tree->node, false);
    for (wlr_scene_rect*& border : toplevel->borders) {
        border = wlr_scene_rect_create(toplevel->scene_tree, 1, 1, &config_.accent.red);
        if (border == nullptr) {
            wlr_log(WLR_ERROR, "Cannot create window border");
        }
    }

    add_listener(toplevel->map, xdg_toplevel.base->surface->events.map,
        &Server::toplevel_map);
    add_listener(toplevel->unmap, xdg_toplevel.base->surface->events.unmap,
        &Server::toplevel_unmap);
    add_listener(toplevel->commit, xdg_toplevel.base->surface->events.commit,
        &Server::toplevel_commit);
    add_listener(toplevel->destroy, xdg_toplevel.events.destroy,
        &Server::toplevel_destroy);
    add_listener(toplevel->request_move, xdg_toplevel.events.request_move,
        &Server::toplevel_request_move);
    add_listener(toplevel->request_resize, xdg_toplevel.events.request_resize,
        &Server::toplevel_request_resize);
    add_listener(toplevel->request_maximize, xdg_toplevel.events.request_maximize,
        &Server::toplevel_request_maximize);
    add_listener(toplevel->request_fullscreen, xdg_toplevel.events.request_fullscreen,
        &Server::toplevel_request_fullscreen);
    add_listener(toplevel->request_minimize, xdg_toplevel.events.request_minimize,
        &Server::toplevel_request_minimize);
    toplevels_.push_back(std::move(toplevel));
}

void Server::set_server_decoration(Toplevel& toplevel) {
    if (toplevel.decoration != nullptr && toplevel.toplevel->base->initialized) {
        wlr_xdg_toplevel_decoration_v1_set_mode(toplevel.decoration,
            WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
    }
}

void Server::on_toplevel_map(Toplevel& toplevel) {
    toplevel.mapped = true;
    toplevel.output = output_at_cursor();
    if (toplevel.workspace == 0) {
        toplevel.workspace = toplevel.output != nullptr ? toplevel.output->workspace : 1;
    }
    if (fullscreen_ == nullptr) {
        focus_toplevel(&toplevel);
    }
    arrange_all();
}

void Server::on_toplevel_unmap(Toplevel& toplevel) {
    if (grabbed_ == &toplevel) {
        end_interactive();
    }
    toplevel.mapped = false;
    wlr_scene_node_set_enabled(&toplevel.scene_tree->node, false);
    if (fullscreen_ == &toplevel) {
        fullscreen_ = nullptr;
        toplevel.fullscreen = false;
    }
    if (focused_ == &toplevel) {
        focused_ = nullptr;
        wlr_seat_keyboard_clear_focus(seat_);
        const auto windows = mapped_windows(toplevel.output);
        if (!windows.empty()) {
            focus_toplevel(windows.front());
        }
    }
    arrange_all();
}

void Server::on_toplevel_destroy(Toplevel& toplevel) {
    if (grabbed_ == &toplevel) {
        end_interactive();
    }
    Output* output = toplevel.output;
    const bool was_focused = focused_ == &toplevel;
    if (fullscreen_ == &toplevel) {
        fullscreen_ = nullptr;
    }
    if (was_focused) {
        focused_ = nullptr;
    }
    const auto iterator = std::find_if(toplevels_.begin(), toplevels_.end(),
        [&toplevel](const auto& candidate) { return candidate.get() == &toplevel; });
    if (iterator != toplevels_.end()) {
        toplevels_.erase(iterator);
    }
    if (was_focused) {
        const auto windows = mapped_windows(output);
        focus_toplevel(windows.empty() ? nullptr : windows.front());
    }
    arrange_all();
}

void Server::on_new_popup(wlr_xdg_popup& xdg_popup) {
    wlr_scene_tree* parent_tree = nullptr;
    if (xdg_popup.parent != nullptr) {
        if (wlr_xdg_surface* parent = wlr_xdg_surface_try_from_wlr_surface(xdg_popup.parent);
            parent != nullptr && parent->data != nullptr) {
            parent_tree = static_cast<wlr_scene_tree*>(parent->data);
        } else if (wlr_layer_surface_v1* parent =
                wlr_layer_surface_v1_try_from_wlr_surface(xdg_popup.parent);
            parent != nullptr) {
            const auto iterator = std::find_if(layer_surfaces_.begin(), layer_surfaces_.end(),
                [parent](const auto& candidate) {
                    return candidate->layer_surface == parent;
                });
            if (iterator != layer_surfaces_.end()) {
                parent_tree = (*iterator)->scene_layer_surface->tree;
            }
        }
    }
    if (parent_tree == nullptr) {
        wlr_log(WLR_ERROR, "Cannot create xdg-popup without a scene parent");
        wlr_xdg_popup_destroy(&xdg_popup);
        return;
    }
    wlr_scene_tree* tree = wlr_scene_xdg_surface_create(parent_tree, xdg_popup.base);
    if (tree == nullptr) {
        wlr_log(WLR_ERROR, "Cannot create scene tree for xdg-popup");
        return;
    }
    xdg_popup.base->data = tree;

    auto popup = std::make_unique<Popup>(*this, xdg_popup);
    add_listener(popup->commit, xdg_popup.base->surface->events.commit,
        &Server::popup_commit);
    add_listener(popup->destroy, xdg_popup.events.destroy, &Server::popup_destroy);
    popups_.push_back(std::move(popup));
}

void Server::on_popup_destroy(Popup& popup) {
    const auto iterator = std::find_if(popups_.begin(), popups_.end(),
        [&popup](const auto& candidate) { return candidate.get() == &popup; });
    if (iterator != popups_.end()) {
        popups_.erase(iterator);
    }
}

void Server::on_new_layer_surface(wlr_layer_surface_v1& surface) {
    Output* output = output_at_cursor();
    if (output == nullptr) {
        wlr_layer_surface_v1_destroy(&surface);
        return;
    }
    if (surface.output == nullptr) {
        surface.output = output->output;
    } else {
        const auto iterator = std::find_if(outputs_.begin(), outputs_.end(),
            [&surface](const auto& candidate) { return candidate->output == surface.output; });
        if (iterator == outputs_.end()) {
            wlr_layer_surface_v1_destroy(&surface);
            return;
        }
        output = iterator->get();
    }

    auto layer_surface = std::make_unique<LayerSurface>(*this, surface);
    layer_surface->output = output;
    wlr_scene_tree* parent = surface.pending.layer == ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND ?
        background_tree_ : surface.pending.layer == ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM ?
        bottom_tree_ : surface.pending.layer == ZWLR_LAYER_SHELL_V1_LAYER_TOP ?
        top_tree_ : overlay_tree_;
    layer_surface->scene_layer_surface = wlr_scene_layer_surface_v1_create(parent, &surface);
    if (layer_surface->scene_layer_surface == nullptr) {
        wlr_log(WLR_ERROR, "Cannot create scene tree for layer surface");
        wlr_layer_surface_v1_destroy(&surface);
        return;
    }
    LayerSurface& reference = *layer_surface;
    add_listener(reference.map, surface.surface->events.map, &Server::layer_surface_map);
    add_listener(reference.unmap, surface.surface->events.unmap, &Server::layer_surface_unmap);
    add_listener(reference.commit, surface.surface->events.commit, &Server::layer_surface_commit);
    add_listener(reference.destroy, surface.events.destroy, &Server::layer_surface_destroy);
    layer_surfaces_.push_back(std::move(layer_surface));
}

void Server::on_layer_surface_map(LayerSurface& layer_surface) {
    layer_surface.mapped = true;
    wlr_scene_node_set_enabled(&layer_surface.scene_layer_surface->tree->node, true);
    arrange_all();
    if (layer_surface.layer_surface->current.keyboard_interactive ==
        ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE) {
        focused_layer_ = &layer_surface;
        wlr_keyboard* keyboard = wlr_seat_get_keyboard(seat_);
        if (keyboard != nullptr) {
            wlr_seat_keyboard_notify_enter(seat_, layer_surface.layer_surface->surface,
                keyboard->keycodes, keyboard->num_keycodes, &keyboard->modifiers);
        } else {
            wlr_seat_keyboard_notify_enter(seat_, layer_surface.layer_surface->surface,
                nullptr, 0, nullptr);
        }
    }
}

void Server::on_layer_surface_unmap(LayerSurface& layer_surface) {
    layer_surface.mapped = false;
    wlr_scene_node_set_enabled(&layer_surface.scene_layer_surface->tree->node, false);
    if (focused_layer_ == &layer_surface) {
        focused_layer_ = nullptr;
        Toplevel* focused = focused_;
        focused_ = nullptr;
        focus_toplevel(focused);
    }
    arrange_all();
}

void Server::on_layer_surface_destroy(LayerSurface& layer_surface) {
    if (focused_layer_ == &layer_surface) {
        focused_layer_ = nullptr;
        Toplevel* focused = focused_;
        focused_ = nullptr;
        focus_toplevel(focused);
    }
    const auto iterator = std::find_if(layer_surfaces_.begin(), layer_surfaces_.end(),
        [&layer_surface](const auto& candidate) {
            return candidate.get() == &layer_surface;
        });
    if (iterator != layer_surfaces_.end()) {
        layer_surfaces_.erase(iterator);
    }
    arrange_all();
}

void Server::server_new_output(wl_listener* listener, void* data) {
    Server* container = wl_container_of(listener, container, new_output_);
    auto& self = *container;
    self.on_new_output(*static_cast<wlr_output*>(data));
}

void Server::output_frame(wl_listener* listener, void*) {
    Output* container = wl_container_of(listener, container, frame);
    auto& output = *container;
    wlr_scene_output* scene_output = wlr_scene_get_scene_output(
        output.server.scene_, output.output);
    if (scene_output != nullptr) {
        wlr_scene_output_commit(scene_output, nullptr);
        timespec now = {};
        clock_gettime(CLOCK_MONOTONIC, &now);
        wlr_scene_output_send_frame_done(scene_output, &now);
    }
}

void Server::output_request_state(wl_listener* listener, void* data) {
    Output* container = wl_container_of(listener, container, request_state);
    auto& output = *container;
    const auto& event = *static_cast<wlr_output_event_request_state*>(data);
    if (wlr_output_commit_state(output.output, event.state)) {
        output.server.refresh_output(output);
        output.server.arrange_all();
    }
}

void Server::output_destroy(wl_listener* listener, void*) {
    Output* container = wl_container_of(listener, container, destroy);
    auto& output = *container;
    output.server.on_output_destroy(output);
}

void Server::server_new_input(wl_listener* listener, void* data) {
    Server* container = wl_container_of(listener, container, new_input_);
    auto& self = *container;
    self.on_new_input(*static_cast<wlr_input_device*>(data));
}

void Server::keyboard_modifiers(wl_listener* listener, void*) {
    Keyboard* container = wl_container_of(listener, container, modifiers);
    auto& keyboard = *container;
    wlr_seat_set_keyboard(keyboard.server.seat_, keyboard.keyboard);
    wlr_seat_keyboard_notify_modifiers(keyboard.server.seat_,
        &keyboard.keyboard->modifiers);
}

void Server::keyboard_key(wl_listener* listener, void* data) {
    Keyboard* container = wl_container_of(listener, container, key);
    auto& keyboard = *container;
    const auto& event = *static_cast<wlr_keyboard_key_event*>(data);
    const std::uint32_t keycode = event.keycode + 8;
    const xkb_keysym_t* symbols = nullptr;
    const int count = xkb_state_key_get_syms(keyboard.keyboard->xkb_state,
        keycode, &symbols);
    const std::uint32_t modifiers = wlr_keyboard_get_modifiers(keyboard.keyboard);
    bool handled = false;
    const auto handle_symbols = [&keyboard, modifiers](const xkb_keysym_t* keysyms, int count) {
        for (int index = 0; index < count; ++index) {
            if (keyboard.server.handle_keybinding(keyboard, keysyms[index], modifiers)) {
                return true;
            }
        }
        return false;
    };
    if (event.state == WL_KEYBOARD_KEY_STATE_PRESSED) {
        handled = handle_symbols(symbols, count);
        if (!handled && (modifiers & WLR_MODIFIER_SHIFT) != 0) {
            const xkb_layout_index_t layout = xkb_state_key_get_layout(
                keyboard.keyboard->xkb_state, keycode);
            const int unshifted_count = xkb_keymap_key_get_syms_by_level(
                keyboard.keyboard->keymap, keycode, layout, 0, &symbols);
            handled = handle_symbols(symbols, unshifted_count);
        }
    }
    if (!handled) {
        wlr_seat_set_keyboard(keyboard.server.seat_, keyboard.keyboard);
        wlr_seat_keyboard_notify_key(keyboard.server.seat_, event.time_msec,
            event.keycode, event.state);
    }
}

void Server::keyboard_destroy(wl_listener* listener, void*) {
    Keyboard* container = wl_container_of(listener, container, destroy);
    auto& keyboard = *container;
    Server& server = keyboard.server;
    const auto iterator = std::find_if(server.keyboards_.begin(), server.keyboards_.end(),
        [&keyboard](const auto& candidate) { return candidate.get() == &keyboard; });
    if (iterator != server.keyboards_.end()) {
        server.keyboards_.erase(iterator);
    }
    server.update_seat_capabilities();
}

void Server::cursor_motion(wl_listener* listener, void* data) {
    Server* container = wl_container_of(listener, container, cursor_motion_);
    auto& self = *container;
    const auto& event = *static_cast<wlr_pointer_motion_event*>(data);
    wlr_cursor_move(self.cursor_, &event.pointer->base, event.delta_x, event.delta_y);
    self.process_cursor_motion(event.time_msec);
}

void Server::cursor_motion_absolute(wl_listener* listener, void* data) {
    Server* container = wl_container_of(listener, container, cursor_motion_absolute_);
    auto& self = *container;
    const auto& event = *static_cast<wlr_pointer_motion_absolute_event*>(data);
    wlr_cursor_warp_absolute(self.cursor_, &event.pointer->base, event.x, event.y);
    self.process_cursor_motion(event.time_msec);
}

void Server::cursor_button(wl_listener* listener, void* data) {
    Server* container = wl_container_of(listener, container, cursor_button_);
    auto& self = *container;
    const auto& event = *static_cast<wlr_pointer_button_event*>(data);
    if (self.cursor_mode_ != CursorMode::passthrough) {
        if (event.state == WL_POINTER_BUTTON_STATE_RELEASED) {
            if (self.grab_from_client_) {
                wlr_seat_pointer_notify_button(self.seat_, event.time_msec, event.button,
                    event.state);
            }
            self.end_interactive();
        }
        return;
    }
    if (event.state == WL_POINTER_BUTTON_STATE_PRESSED) {
        double surface_x = 0.0;
        double surface_y = 0.0;
        wlr_surface* surface = nullptr;
        Toplevel* pressed = self.toplevel_at(self.cursor_->x, self.cursor_->y,
            &surface, &surface_x, &surface_y);
        wlr_keyboard* keyboard = wlr_seat_get_keyboard(self.seat_);
        const bool alt = keyboard != nullptr &&
            (wlr_keyboard_get_modifiers(keyboard) & WLR_MODIFIER_ALT) != 0;
        if (alt && pressed != nullptr && event.button == BTN_LEFT) {
            self.begin_interactive_move(*pressed, false);
            return;
        }
        if (alt && pressed != nullptr && event.button == BTN_RIGHT) {
            if (pressed->floating) {
                const wlr_box& geometry = pressed->toplevel->base->geometry;
                std::uint32_t edges = self.cursor_->y < pressed->layout_y + geometry.height / 2.0 ?
                    WLR_EDGE_TOP : WLR_EDGE_BOTTOM;
                edges |= self.cursor_->x < pressed->layout_x + geometry.width / 2.0 ?
                    WLR_EDGE_LEFT : WLR_EDGE_RIGHT;
                self.begin_interactive_resize(*pressed, edges, false);
                return;
            }
            self.begin_interactive_stack_resize(*pressed);
            if (self.cursor_mode_ != CursorMode::passthrough) {
                return;
            }
        }
        if (pressed != nullptr || surface == nullptr) {
            self.focus_toplevel(pressed);
        }
    }
    wlr_seat_pointer_notify_button(self.seat_, event.time_msec, event.button,
        event.state);
}

void Server::cursor_axis(wl_listener* listener, void* data) {
    Server* container = wl_container_of(listener, container, cursor_axis_);
    auto& self = *container;
    const auto& event = *static_cast<wlr_pointer_axis_event*>(data);
    wlr_seat_pointer_notify_axis(self.seat_, event.time_msec, event.orientation,
        event.delta, event.delta_discrete, event.source, event.relative_direction);
}

void Server::cursor_frame(wl_listener* listener, void*) {
    Server* container = wl_container_of(listener, container, cursor_frame_);
    auto& self = *container;
    wlr_seat_pointer_notify_frame(self.seat_);
}

void Server::seat_request_cursor(wl_listener* listener, void* data) {
    Server* container = wl_container_of(listener, container, request_cursor_);
    auto& self = *container;
    const auto& event = *static_cast<wlr_seat_pointer_request_set_cursor_event*>(data);
    if (self.seat_->pointer_state.focused_client == event.seat_client) {
        wlr_cursor_set_surface(self.cursor_, event.surface, event.hotspot_x,
            event.hotspot_y);
    }
}

void Server::seat_pointer_focus_change(wl_listener* listener, void* data) {
    Server* container = wl_container_of(listener, container, pointer_focus_change_);
    auto& self = *container;
    const auto& event = *static_cast<wlr_seat_pointer_focus_change_event*>(data);
    if (event.new_surface == nullptr) {
        wlr_cursor_set_xcursor(self.cursor_, self.cursor_manager_, "default");
    }
}

void Server::seat_request_selection(wl_listener* listener, void* data) {
    Server* container = wl_container_of(listener, container, request_selection_);
    auto& self = *container;
    const auto& event = *static_cast<wlr_seat_request_set_selection_event*>(data);
    wlr_seat_set_selection(self.seat_, event.source, event.serial);
}

void Server::server_new_toplevel(wl_listener* listener, void* data) {
    Server* container = wl_container_of(listener, container, new_toplevel_);
    auto& self = *container;
    self.on_new_toplevel(*static_cast<wlr_xdg_toplevel*>(data));
}

void Server::server_new_decoration(wl_listener* listener, void* data) {
    Server* container = wl_container_of(listener, container, new_decoration_);
    auto& self = *container;
    auto& decoration = *static_cast<wlr_xdg_toplevel_decoration_v1*>(data);
    auto* scene_tree = static_cast<wlr_scene_tree*>(decoration.toplevel->base->data);
    if (scene_tree == nullptr || scene_tree->node.data == nullptr) {
        return;
    }
    auto& toplevel = *static_cast<Toplevel*>(scene_tree->node.data);
    toplevel.decoration = &decoration;
    self.add_listener(toplevel.decoration_request_mode, decoration.events.request_mode,
        &Server::toplevel_decoration_request_mode);
    self.add_listener(toplevel.decoration_destroy, decoration.events.destroy,
        &Server::toplevel_decoration_destroy);
    self.set_server_decoration(toplevel);
}

void Server::toplevel_map(wl_listener* listener, void*) {
    Toplevel* container = wl_container_of(listener, container, map);
    auto& toplevel = *container;
    toplevel.server.on_toplevel_map(toplevel);
}

void Server::toplevel_unmap(wl_listener* listener, void*) {
    Toplevel* container = wl_container_of(listener, container, unmap);
    auto& toplevel = *container;
    toplevel.server.on_toplevel_unmap(toplevel);
}

void Server::toplevel_commit(wl_listener* listener, void*) {
    Toplevel* container = wl_container_of(listener, container, commit);
    auto& toplevel = *container;
    if (toplevel.toplevel->base->initial_commit) {
        wlr_xdg_toplevel_set_tiled(toplevel.toplevel,
            WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT);
        wlr_xdg_toplevel_set_wm_capabilities(toplevel.toplevel,
            WLR_XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN);
        wlr_xdg_toplevel_set_size(toplevel.toplevel, 0, 0);
    }
    toplevel.server.set_server_decoration(toplevel);
    toplevel.server.update_decoration(toplevel);
}

void Server::toplevel_destroy(wl_listener* listener, void*) {
    Toplevel* container = wl_container_of(listener, container, destroy);
    auto& toplevel = *container;
    toplevel.server.on_toplevel_destroy(toplevel);
}

void Server::toplevel_decoration_request_mode(wl_listener* listener, void*) {
    Toplevel* container = wl_container_of(listener, container, decoration_request_mode);
    auto& toplevel = *container;
    toplevel.server.set_server_decoration(toplevel);
}

void Server::toplevel_decoration_destroy(wl_listener* listener, void*) {
    Toplevel* container = wl_container_of(listener, container, decoration_destroy);
    auto& toplevel = *container;
    toplevel.server.remove_listener(toplevel.decoration_request_mode);
    toplevel.server.remove_listener(toplevel.decoration_destroy);
    toplevel.decoration = nullptr;
}

void Server::toplevel_request_move(wl_listener* listener, void*) {
    Toplevel* container = wl_container_of(listener, container, request_move);
    auto& toplevel = *container;
    if (toplevel.toplevel->base->initialized) {
        toplevel.server.begin_interactive_move(toplevel);
    }
}

void Server::toplevel_request_resize(wl_listener* listener, void* data) {
    Toplevel* container = wl_container_of(listener, container, request_resize);
    auto& toplevel = *container;
    const auto& event = *static_cast<wlr_xdg_toplevel_resize_event*>(data);
    if (toplevel.toplevel->base->initialized) {
        toplevel.server.begin_interactive_resize(toplevel, event.edges);
    }
}

void Server::toplevel_request_maximize(wl_listener* listener, void*) {
    Toplevel* container = wl_container_of(listener, container, request_maximize);
    auto& toplevel = *container;
    if (toplevel.toplevel->base->initialized) {
        wlr_xdg_toplevel_set_maximized(toplevel.toplevel, false);
    }
}

void Server::toplevel_request_fullscreen(wl_listener* listener, void*) {
    Toplevel* container = wl_container_of(listener, container, request_fullscreen);
    auto& toplevel = *container;
    if (toplevel.toplevel->base->initialized) {
        toplevel.server.set_fullscreen(toplevel,
            toplevel.toplevel->requested.fullscreen);
    }
}

void Server::toplevel_request_minimize(wl_listener* listener, void*) {
    Toplevel* container = wl_container_of(listener, container, request_minimize);
    auto& toplevel = *container;
    if (toplevel.toplevel->base->initialized) {
        wlr_xdg_surface_schedule_configure(toplevel.toplevel->base);
    }
}

void Server::server_new_popup(wl_listener* listener, void* data) {
    Server* container = wl_container_of(listener, container, new_popup_);
    auto& self = *container;
    self.on_new_popup(*static_cast<wlr_xdg_popup*>(data));
}

void Server::server_new_layer_surface(wl_listener* listener, void* data) {
    Server* container = wl_container_of(listener, container, new_layer_surface_);
    auto& self = *container;
    self.on_new_layer_surface(*static_cast<wlr_layer_surface_v1*>(data));
}

void Server::layer_surface_map(wl_listener* listener, void*) {
    LayerSurface* container = wl_container_of(listener, container, map);
    container->server.on_layer_surface_map(*container);
}

void Server::layer_surface_unmap(wl_listener* listener, void*) {
    LayerSurface* container = wl_container_of(listener, container, unmap);
    container->server.on_layer_surface_unmap(*container);
}

void Server::layer_surface_commit(wl_listener* listener, void*) {
    LayerSurface* container = wl_container_of(listener, container, commit);
    container->server.arrange_all();
}

void Server::layer_surface_destroy(wl_listener* listener, void*) {
    LayerSurface* container = wl_container_of(listener, container, destroy);
    container->server.on_layer_surface_destroy(*container);
}

void Server::popup_commit(wl_listener* listener, void*) {
    Popup* container = wl_container_of(listener, container, commit);
    auto& popup = *container;
    if (popup.popup->base->initial_commit) {
        wlr_xdg_surface_schedule_configure(popup.popup->base);
    }
}

void Server::popup_destroy(wl_listener* listener, void*) {
    Popup* container = wl_container_of(listener, container, destroy);
    auto& popup = *container;
    popup.server.on_popup_destroy(popup);
}

} // namespace gcwm

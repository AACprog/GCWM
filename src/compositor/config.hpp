#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <string>

#include <xkbcommon/xkbcommon.h>

namespace gcwm {

constexpr int workspace_count = 9;

struct Color {
    float red = 0.0F;
    float green = 0.0F;
    float blue = 0.0F;
    float alpha = 1.0F;
};

struct Hotkey {
    std::uint32_t modifiers = 0;
    xkb_keysym_t symbol = XKB_KEY_NoSymbol;
};

struct Hotkeys {
    Hotkey terminal;
    Hotkey launcher;
    Hotkey close;
    Hotkey quit;
    Hotkey focus_next;
    Hotkey focus_previous;
    Hotkey focus_left;
    Hotkey focus_right;
    Hotkey focus_up;
    Hotkey focus_down;
    Hotkey master_decrease;
    Hotkey master_increase;
    Hotkey swap_previous;
    Hotkey swap_next;
    Hotkey height_decrease;
    Hotkey height_increase;
    Hotkey width_decrease;
    Hotkey width_increase;
    Hotkey promote;
    Hotkey floating;
    Hotkey fullscreen;
    std::array<Hotkey, workspace_count> workspaces;
    std::array<Hotkey, workspace_count> move_to_workspace;
};

struct Config {
    Config();

    std::string terminal;
    std::string launcher;
    std::string status_bar;
    Color background;
    Color accent;
    Color inactive_border;
    int gaps;
    int border_width;
    double master_ratio;
    Hotkeys hotkeys;
};

std::filesystem::path default_config_path();
Config load_config(const std::filesystem::path& path);

} // namespace gcwm

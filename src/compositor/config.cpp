#include "config.hpp"
#include "wlroots.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <stdexcept>
#include <string_view>
#include <vector>

namespace gcwm {

namespace {

std::string trim(std::string_view value) {
    const auto is_space = [](unsigned char character) {
        return std::isspace(character) != 0;
    };
    while (!value.empty() && is_space(static_cast<unsigned char>(value.front()))) {
        value.remove_prefix(1);
    }
    while (!value.empty() && is_space(static_cast<unsigned char>(value.back()))) {
        value.remove_suffix(1);
    }
    return std::string(value);
}

std::string lowercase(std::string_view value) {
    std::string result(value);
    std::transform(result.begin(), result.end(), result.begin(),
        [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
    return result;
}

Color parse_color(std::string_view value) {
    if ((value.size() != 7 && value.size() != 9) || value.front() != '#') {
        throw std::invalid_argument("colors must use #RRGGBB or #RRGGBBAA");
    }
    const auto channel = [value](std::size_t offset) {
        unsigned int parsed = 0;
        const auto result = std::from_chars(value.data() + offset,
            value.data() + offset + 2, parsed, 16);
        if (result.ec != std::errc() || result.ptr != value.data() + offset + 2) {
            throw std::invalid_argument("colors must contain only hexadecimal digits");
        }
        return static_cast<float>(parsed) / 255.0F;
    };
    return {channel(1), channel(3), channel(5),
        value.size() == 9 ? channel(7) : 1.0F};
}

int parse_integer(std::string_view value, int minimum, int maximum) {
    int parsed = 0;
    const auto result = std::from_chars(value.data(), value.data() + value.size(), parsed);
    if (result.ec != std::errc() || result.ptr != value.data() + value.size() ||
        parsed < minimum || parsed > maximum) {
        throw std::invalid_argument("expected an integer from " +
            std::to_string(minimum) + " to " + std::to_string(maximum));
    }
    return parsed;
}

double parse_ratio(std::string_view value) {
    const std::string owned(value);
    char* end = nullptr;
    errno = 0;
    const double parsed = std::strtod(owned.c_str(), &end);
    if (errno != 0 || end != owned.c_str() + owned.size() || !std::isfinite(parsed) ||
        parsed < 0.2 || parsed > 0.8) {
        throw std::invalid_argument("master_ratio must be a number from 0.2 to 0.8");
    }
    return parsed;
}

Hotkey parse_hotkey(std::string_view value) {
    Hotkey hotkey;
    while (!value.empty()) {
        const std::size_t separator = value.find('+');
        const std::string part = trim(value.substr(0, separator));
        if (part.empty()) {
            throw std::invalid_argument("hotkeys contain an empty key or modifier");
        }
        if (separator == std::string_view::npos) {
            hotkey.symbol = xkb_keysym_from_name(part.c_str(), XKB_KEYSYM_CASE_INSENSITIVE);
            if (hotkey.symbol == XKB_KEY_NoSymbol) {
                throw std::invalid_argument("unknown XKB key name: " + part);
            }
            break;
        }

        const std::string modifier = lowercase(part);
        std::uint32_t mask = 0;
        if (modifier == "alt") {
            mask = WLR_MODIFIER_ALT;
        } else if (modifier == "shift") {
            mask = WLR_MODIFIER_SHIFT;
        } else if (modifier == "ctrl" || modifier == "control") {
            mask = WLR_MODIFIER_CTRL;
        } else if (modifier == "super" || modifier == "logo") {
            mask = WLR_MODIFIER_LOGO;
        } else {
            throw std::invalid_argument("unknown modifier: " + part);
        }
        if ((hotkey.modifiers & mask) != 0) {
            throw std::invalid_argument("duplicate hotkey modifier: " + part);
        }
        hotkey.modifiers |= mask;
        value.remove_prefix(separator + 1);
    }
    if (hotkey.symbol == XKB_KEY_NoSymbol) {
        throw std::invalid_argument("hotkeys must end with an XKB key name");
    }
    hotkey.symbol = xkb_keysym_to_lower(hotkey.symbol);
    if (hotkey.modifiers == 0) {
        throw std::invalid_argument("hotkeys must include Alt, Ctrl, Shift, or Super");
    }
    return hotkey;
}

Hotkey& hotkey_for_key(Config& config, std::string_view key) {
    if (key == "hotkey_terminal") return config.hotkeys.terminal;
    if (key == "hotkey_launcher") return config.hotkeys.launcher;
    if (key == "hotkey_close") return config.hotkeys.close;
    if (key == "hotkey_quit") return config.hotkeys.quit;
    if (key == "hotkey_focus_next") return config.hotkeys.focus_next;
    if (key == "hotkey_focus_previous") return config.hotkeys.focus_previous;
    if (key == "hotkey_focus_left") return config.hotkeys.focus_left;
    if (key == "hotkey_focus_right") return config.hotkeys.focus_right;
    if (key == "hotkey_focus_up") return config.hotkeys.focus_up;
    if (key == "hotkey_focus_down") return config.hotkeys.focus_down;
    if (key == "hotkey_master_decrease") return config.hotkeys.master_decrease;
    if (key == "hotkey_master_increase") return config.hotkeys.master_increase;
    if (key == "hotkey_swap_previous") return config.hotkeys.swap_previous;
    if (key == "hotkey_swap_next") return config.hotkeys.swap_next;
    if (key == "hotkey_height_decrease") return config.hotkeys.height_decrease;
    if (key == "hotkey_height_increase") return config.hotkeys.height_increase;
    if (key == "hotkey_width_decrease") return config.hotkeys.width_decrease;
    if (key == "hotkey_width_increase") return config.hotkeys.width_increase;
    if (key == "hotkey_promote") return config.hotkeys.promote;
    if (key == "hotkey_float") return config.hotkeys.floating;
    if (key == "hotkey_fullscreen") return config.hotkeys.fullscreen;
    constexpr std::string_view workspace_prefix = "hotkey_workspace_";
    constexpr std::string_view move_prefix = "hotkey_move_to_workspace_";
    if (key.starts_with(workspace_prefix)) {
        const int workspace = parse_integer(key.substr(workspace_prefix.size()),
            1, workspace_count);
        return config.hotkeys.workspaces[static_cast<std::size_t>(workspace - 1)];
    }
    if (key.starts_with(move_prefix)) {
        const int workspace = parse_integer(key.substr(move_prefix.size()),
            1, workspace_count);
        return config.hotkeys.move_to_workspace[static_cast<std::size_t>(workspace - 1)];
    }
    throw std::invalid_argument("unknown hotkey setting");
}

void validate_unique_hotkeys(const Config& config) {
    std::vector<Hotkey> hotkeys = {
        config.hotkeys.terminal, config.hotkeys.launcher, config.hotkeys.close, config.hotkeys.quit,
        config.hotkeys.focus_next, config.hotkeys.focus_previous,
        config.hotkeys.focus_left, config.hotkeys.focus_right,
        config.hotkeys.focus_up, config.hotkeys.focus_down,
        config.hotkeys.master_decrease, config.hotkeys.master_increase,
        config.hotkeys.swap_previous, config.hotkeys.swap_next,
        config.hotkeys.height_decrease, config.hotkeys.height_increase,
        config.hotkeys.width_decrease, config.hotkeys.width_increase,
        config.hotkeys.promote, config.hotkeys.floating, config.hotkeys.fullscreen,
    };
    hotkeys.insert(hotkeys.end(), config.hotkeys.workspaces.begin(),
        config.hotkeys.workspaces.end());
    hotkeys.insert(hotkeys.end(), config.hotkeys.move_to_workspace.begin(),
        config.hotkeys.move_to_workspace.end());
    for (std::size_t first = 0; first < hotkeys.size(); ++first) {
        for (std::size_t second = first + 1; second < hotkeys.size(); ++second) {
            if (hotkeys[first].modifiers == hotkeys[second].modifiers &&
                xkb_keysym_to_lower(hotkeys[first].symbol) ==
                    xkb_keysym_to_lower(hotkeys[second].symbol)) {
                throw std::invalid_argument("multiple actions use the same hotkey");
            }
        }
    }
}

} // namespace

Config::Config()
    : terminal("foot"),
      launcher("fuzzel"),
      status_bar("waybar"),
      background{0.035F, 0.043F, 0.059F, 1.0F},
      accent{0.478F, 0.635F, 0.969F, 1.0F},
      inactive_border{0.16F, 0.18F, 0.26F, 1.0F},
      gaps(8), border_width(2), master_ratio(0.55) {
    hotkeys.terminal = {WLR_MODIFIER_ALT, XKB_KEY_Return};
    hotkeys.launcher = {WLR_MODIFIER_ALT | WLR_MODIFIER_CTRL, XKB_KEY_Return};
    hotkeys.close = {WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT, XKB_KEY_q};
    hotkeys.quit = {WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT, XKB_KEY_e};
    hotkeys.focus_next = {WLR_MODIFIER_ALT, XKB_KEY_j};
    hotkeys.focus_previous = {WLR_MODIFIER_ALT, XKB_KEY_k};
    hotkeys.focus_left = {WLR_MODIFIER_ALT, XKB_KEY_Left};
    hotkeys.focus_right = {WLR_MODIFIER_ALT, XKB_KEY_Right};
    hotkeys.focus_up = {WLR_MODIFIER_ALT, XKB_KEY_Up};
    hotkeys.focus_down = {WLR_MODIFIER_ALT, XKB_KEY_Down};
    hotkeys.master_decrease = {WLR_MODIFIER_ALT, XKB_KEY_h};
    hotkeys.master_increase = {WLR_MODIFIER_ALT, XKB_KEY_l};
    hotkeys.swap_previous = {WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT, XKB_KEY_k};
    hotkeys.swap_next = {WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT, XKB_KEY_j};
    hotkeys.height_decrease = {WLR_MODIFIER_ALT | WLR_MODIFIER_CTRL, XKB_KEY_k};
    hotkeys.height_increase = {WLR_MODIFIER_ALT | WLR_MODIFIER_CTRL, XKB_KEY_j};
    hotkeys.width_decrease = {WLR_MODIFIER_ALT | WLR_MODIFIER_CTRL, XKB_KEY_h};
    hotkeys.width_increase = {WLR_MODIFIER_ALT | WLR_MODIFIER_CTRL, XKB_KEY_l};
    hotkeys.promote = {WLR_MODIFIER_ALT, XKB_KEY_space};
    hotkeys.floating = {WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT, XKB_KEY_space};
    hotkeys.fullscreen = {WLR_MODIFIER_ALT, XKB_KEY_f};
    for (std::size_t index = 0; index < hotkeys.workspaces.size(); ++index) {
        const auto symbol = static_cast<xkb_keysym_t>(XKB_KEY_1 + static_cast<int>(index));
        hotkeys.workspaces[index] = {WLR_MODIFIER_ALT, symbol};
        hotkeys.move_to_workspace[index] = {WLR_MODIFIER_ALT | WLR_MODIFIER_SHIFT, symbol};
    }
}

std::filesystem::path default_config_path() {
    if (const char* config_home = std::getenv("XDG_CONFIG_HOME");
        config_home != nullptr && *config_home != '\0') {
        return std::filesystem::path(config_home) / "gcwm" / "config";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && *home != '\0') {
        return std::filesystem::path(home) / ".config" / "gcwm" / "config";
    }
    throw std::runtime_error("Neither XDG_CONFIG_HOME nor HOME is set");
}

Config load_config(const std::filesystem::path& path) {
    std::ifstream input(path);
    if (!input) {
        throw std::runtime_error("Cannot open config file: " + path.string());
    }

    Config config;
    std::string line;
    std::size_t line_number = 0;
    try {
        while (std::getline(input, line)) {
            ++line_number;
            if (!line.empty() && line.back() == '\r') {
                line.pop_back();
            }
            const std::string content = trim(line);
            if (content.empty() || content.front() == '#' || content.front() == ';') {
                continue;
            }
            const std::size_t separator = content.find('=');
            if (separator == std::string::npos) {
                throw std::invalid_argument("expected key = value");
            }
            const std::string key = lowercase(trim(std::string_view(content).substr(0,
                separator)));
            const std::string value = trim(std::string_view(content).substr(separator + 1));
            if (key == "terminal") {
                if (value.empty()) throw std::invalid_argument("terminal cannot be empty");
                config.terminal = value;
            } else if (key == "launcher") {
                if (value.empty()) throw std::invalid_argument("launcher cannot be empty");
                config.launcher = value;
            } else if (key == "status_bar") {
                config.status_bar = value;
            } else if (key == "background_color") {
                config.background = parse_color(value);
            } else if (key == "accent_color") {
                config.accent = parse_color(value);
            } else if (key == "inactive_border_color") {
                config.inactive_border = parse_color(value);
            } else if (key == "gaps") {
                config.gaps = parse_integer(value, 0, 256);
            } else if (key == "border_width") {
                config.border_width = parse_integer(value, 0, 64);
            } else if (key == "master_ratio") {
                config.master_ratio = parse_ratio(value);
            } else if (key.starts_with("hotkey_")) {
                hotkey_for_key(config, key) = parse_hotkey(value);
            } else {
                throw std::invalid_argument("unknown setting: " + key);
            }
        }
        if (input.bad()) {
            throw std::runtime_error("Failed while reading config file");
        }
        validate_unique_hotkeys(config);
    } catch (const std::exception& error) {
        throw std::runtime_error(path.string() + ":" + std::to_string(line_number) +
            ": " + error.what());
    }
    return config;
}

} // namespace gcwm

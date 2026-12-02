#pragma once

#include "settings.hpp"
#include <imgui.h>
#include <string>
#include <vector>

namespace sight {

struct Choice {
    std::string id;
    std::string label;
};

struct ImageView {
    ImTextureID texture{};
    int width = 0;
    int height = 0;
};

struct MenuState {
    bool open = false;
    bool binding = false;
};

struct MenuActions {
    bool changed = false;
    bool refresh = false;
    bool preview_bell = false;
};

bool valid_menu_key(int vk);
bool handle_menu_key(int pressed_vk, MenuState &state, Settings &settings);
MenuActions draw_menu(MenuState &state, Settings &settings, const ImageView &image,
                      const std::vector<Choice> &sights, const std::vector<Choice> &bells,
                      const std::string &status, const std::string &hud);

}

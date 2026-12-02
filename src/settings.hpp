#pragma once

#include <array>
#include <string>

namespace sight {

struct Settings {
    bool enabled = true;
    std::string sight;
    std::string bell;
    float size = 26.0f;
    bool gap_auto = true;
    float gap = 18.0f;
    float dot = 0.0f;
    float opacity = 1.0f;
    std::array<float, 4> color = {1.0f, 1.0f, 1.0f, 1.0f};
    bool hit_flash = true;
    std::array<float, 4> hit_color = {1.0f, 0.28f, 0.22f, 1.0f};
    float outline = 1.0f;
    int offset_x = 0;
    int offset_y = 0;
    int menu_key = 0x2D;
    float volume = 0.7f;
    bool kill_only = false;
    bool light_preview = false;
    int menu_page = 0;
};

}

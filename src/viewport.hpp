#pragma once

#include "library.hpp"
#include "menu.hpp"
#include "renderer.hpp"
#include <array>

namespace sight {
class Viewport {
public:
    static std::unique_ptr<Viewport> create(Library &library, MenuState &menu, IUnknown *chain,
                                            IUnknown *queue, HWND window);
    ~Viewport();
    bool frame();
    bool message(HWND window, UINT msg, WPARAM wp, LPARAM lp);
    bool visible() const { return menu_.open || was_open_; }
    HWND window() const { return window_; }
    bool open() const { return menu_.open; }

private:
    Viewport(Library &library, MenuState &menu) : library_(library), menu_(menu) {}
    void update_image();
    void poll_input();
    void follow_cursor(bool show);

    Library &library_;
    MenuState &menu_;
    std::unique_ptr<Renderer> renderer_;
    ImGuiContext *context_ = nullptr;
    HWND window_ = nullptr;
    bool platform_ready_ = false;
    ImageView image_;
    std::string selected_, image_error_;
    uint64_t revision_ = 0;
    std::array<bool, 5> buttons_{};
    SIZE last_size_{};
    bool was_open_ = false;
    bool cursor_shown_ = false;
    float fps_ = 0.0f;
    UINT last_msg_ = 0;
    WPARAM last_wp_ = 0;
    LPARAM last_lp_ = 0;
    ULONGLONG last_tick_ = 0;
    bool last_swallow_ = false;
};
}

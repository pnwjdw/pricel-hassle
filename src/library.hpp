#pragma once

#include "bell.hpp"
#include "hud.hpp"
#include "media.hpp"
#include "menu.hpp"
#include <windows.h>
#include <array>
#include <chrono>
#include <functional>

namespace sight {

class Library {
public:
    explicit Library(std::filesystem::path root);
    ~Library();
    Library(const Library &) = delete;
    Library &operator=(const Library &) = delete;
    void attach(std::function<void()> push);
    void refresh();
    void poll();
    void settings_changed();
    void flush();
    void preview_bell();
    const media::Asset *selected_sight() const;
    const media::Asset *selected_bell() const;
    HudState hud(unsigned short port, float hole) const;

    Settings settings;
    std::vector<Choice> sights;
    std::vector<Choice> bells;
    std::string status;
    uint64_t revision = 0;

private:
    using Clock = std::chrono::steady_clock;
    std::filesystem::path root_;
    std::vector<media::Asset> sights_;
    std::vector<media::Asset> bells_;
    std::array<HANDLE, 2> watches_{INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE};
    Bell bell_preview_;
    Clock::time_point next_poll_{}, retry_watch_at_{}, refresh_at_{}, save_at_{};
    std::function<void()> push_;
    bool dirty_ = false;
};

}

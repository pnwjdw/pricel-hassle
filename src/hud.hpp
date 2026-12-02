#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

namespace sight {

struct HudState {
    bool enabled = true;
    std::string url;
    float size = 26.0f;
    float gap = 0.0f;
    float hole = 0.0f;
    float dot = 0.0f;
    float opacity = 1.0f;
    std::string arm_filter;
    std::string dot_color = "rgba(255,255,255,1)";
    float outline = 1.0f;
    int offset_x = 0;
    int offset_y = 0;
    bool hit_flash = true;
    std::string hit_arm_filter;
    std::string hit_dot_color = "rgba(255,71,56,1)";
    bool kill_only = false;
};

class Hud {
public:
    ~Hud();

    void start(unsigned short port, std::function<bool()> alive);
    void stop();
    void apply(const HudState& state);

    bool connected() const noexcept { return connected_; }
    std::string error();

private:
    bool loop();
    bool discover(std::string& socket_url, std::string& page_id);
    bool connect(std::string& socket_url);
    bool evaluate(const std::string& script);
    bool send_text(const std::string& payload);
    bool pump(int timeout_ms);
    bool handshake(const std::string& host, unsigned short port, const std::string& path);
    void install(const std::string& state);

    mutable std::mutex guard_;
    std::thread worker_;
    std::string error_;
    std::string state_;
    std::uintptr_t socket_ = ~std::uintptr_t{0};
    unsigned short port_ = 0;
    int sequence_ = 0;
    bool connected_ = false;
    bool installed_ = false;
    bool pending_ = false;
    bool stopping_ = false;
    bool failed_ = false;
    std::function<bool()> alive_;
};

std::string hud_filter(float r, float g, float b);

}

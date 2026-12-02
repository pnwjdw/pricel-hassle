#pragma once

#include "media.hpp"
#include "menu.hpp"
#include <unknwn.h>
#include <cmath>
#include <memory>

namespace sight {
inline ImVec2 framebuffer_scale(ImVec2 display, unsigned width, unsigned height) noexcept {
    const auto axis_scale = [](float logical, unsigned pixels) {
        const float physical = static_cast<float>(pixels);
        const float scale = physical / logical;
        return logical * scale < physical ? std::nextafter(scale, scale + 1.0f) : scale;
    };
    return {axis_scale(display.x, width), axis_scale(display.y, height)};
}

class Renderer {
public:
    virtual ~Renderer() = default;
    virtual const char *name() const noexcept = 0;
    virtual void new_frame() = 0;
    virtual bool draw(ImDrawData *data) = 0;
    virtual ImageView upload(const media::Image &image) = 0;
    virtual void clear_image() = 0;
    virtual void *window() const noexcept = 0;
};

std::unique_ptr<Renderer> create_dxgi(IUnknown *swapchain, void *window_override = nullptr);
std::unique_ptr<Renderer> create_dx12(IUnknown *swapchain, IUnknown *direct_queue);
}

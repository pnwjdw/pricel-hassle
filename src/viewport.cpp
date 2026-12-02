#include "viewport.hpp"
#include "hook.hpp"
#include "paths.hpp"
#include <backends/imgui_impl_win32.h>
#include <cstdio>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND, UINT, WPARAM, LPARAM);

namespace sight {
std::unique_ptr<Viewport> Viewport::create(Library &library, MenuState &menu, IUnknown *chain,
                                          IUnknown *queue, HWND window) {
    if (!chain || !window) return {};
    auto result = std::unique_ptr<Viewport>(new Viewport(library, menu));
    result->window_ = window;
    result->context_ = ImGui::CreateContext();
    if (!result->context_) return {};
    ImGui::SetCurrentContext(result->context_);
    auto &io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    const auto font = interface_font();
    if (!font.empty()) io.Fonts->AddFontFromFileTTF(font.u8string().c_str(), 17.0f);
    if (queue) result->renderer_ = create_dx12(chain, queue);
    if (!result->renderer_) result->renderer_ = create_dxgi(chain);
    if (!result->renderer_) return {};
    result->platform_ready_ = ImGui_ImplWin32_Init(window);
    if (!result->platform_ready_) return {};
    RECT client{};
    if (GetClientRect(window, &client)) result->last_size_ = {client.right, client.bottom};
    result->update_image();
    return result;
}

Viewport::~Viewport() {
    follow_cursor(false);
    if (!context_) return;
    ImGui::SetCurrentContext(context_);
    renderer_.reset();
    if (platform_ready_) ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext(context_);
}

void Viewport::follow_cursor(bool show) {
    if (show) {
        if (!cursor_shown_) while (ShowCursor(FALSE) >= 0) {}
        ClipCursor(nullptr);
    } else if (cursor_shown_) {
        while (ShowCursor(TRUE) < 0) {}
    }
    cursor_shown_ = show;
}

void Viewport::update_image() {
    revision_ = library_.revision;
    selected_ = library_.settings.sight;
    image_ = {};
    image_error_.clear();
    renderer_->clear_image();
    auto *found = library_.selected_sight();
    if (!found) {
        image_error_ = "Выберите прицел из списка";
        return;
    }
    try {
        image_ = renderer_->upload(media::decode_original(*found));
        if (!image_.texture) image_error_ = "Не удалось создать текстуру";
    } catch (const std::exception &e) {
        image_error_ = e.what();
    }
}

void Viewport::poll_input() {
    auto &io = ImGui::GetIO();
    POINT pos{};
    if (GetCursorPos(&pos) && ScreenToClient(window_, &pos))
        io.AddMousePosEvent(static_cast<float>(pos.x), static_cast<float>(pos.y));
    constexpr int keys[] = {VK_LBUTTON, VK_RBUTTON, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2};
    for (int i = 0; i < 5; ++i) {
        const bool down = (GetAsyncKeyState(keys[i]) & 0x8000) != 0;
        if (down != buttons_[i]) io.AddMouseButtonEvent(i, down);
        buttons_[i] = down;
    }
}

bool Viewport::frame() {
    ImGui::SetCurrentContext(context_);
    library_.poll();
    drain_events();
    const bool showing = visible();
    follow_cursor(menu_.open);
    if (!showing) return true;
    RECT client{};
    if (!GetClientRect(window_, &client)) return false;
    if (client.right <= 0 || client.bottom <= 0 || IsIconic(window_)) return true;
    if (client.right != last_size_.cx || client.bottom != last_size_.cy) {
        last_size_ = {client.right, client.bottom};
        update_image();
    }
    const bool changed = revision_ != library_.revision || selected_ != library_.settings.sight;
    if (changed) update_image();
    renderer_->new_frame();
    ImGui_ImplWin32_NewFrame();
    auto &io = ImGui::GetIO();
    if (menu_.open) poll_input();
    io.MouseDrawCursor = menu_.open;
    ImGui::NewFrame();
    bool open = menu_.open;
    if (open) {
        char hud[96];
        const auto error = library_.status;
        const auto *selected = library_.selected_sight();
        if (library_.settings.sight.empty() || !selected)
            std::snprintf(hud, sizeof(hud), "Прицел не выбран");
        else if (!image_error_.empty())
            std::snprintf(hud, sizeof(hud), "%s", image_error_.c_str());
        else
            std::snprintf(hud, sizeof(hud), "Прицел загружен, %.0f кадров в секунду", io.Framerate);
        const auto actions = draw_menu(menu_, library_.settings, image_, library_.sights, library_.bells,
                                       error, hud);
        if (actions.changed) library_.settings_changed();
        if (actions.refresh) library_.refresh();
        if (actions.preview_bell) library_.preview_bell();
    }
    if (was_open_ && !menu_.open) library_.flush();
    was_open_ = menu_.open;
    ImGui::Render();
    if (!renderer_->draw(ImGui::GetDrawData())) return false;
    return true;
}

bool Viewport::message(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    if (window != window_) return false;
    ImGui::SetCurrentContext(context_);
    const ULONGLONG now = GetTickCount64();
    const bool repeated = msg == last_msg_ && wp == last_wp_ && lp == last_lp_ && now - last_tick_ < 3;
    last_msg_ = msg;
    last_wp_ = wp;
    last_lp_ = lp;
    last_tick_ = now;
    if (repeated) return last_swallow_;
    const bool previous = menu_.open;
    if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) && !(lp & (1LL << 30))) {
        if (handle_menu_key(static_cast<int>(wp), menu_, library_.settings)) library_.settings_changed();
    }
    if (menu_.open) ImGui_ImplWin32_WndProcHandler(window, msg, wp, lp);
    const bool relevant = (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) ||
                          (msg >= WM_KEYFIRST && msg <= WM_KEYLAST) || msg == WM_INPUT;
    last_swallow_ = relevant && (menu_.open || previous);
    return last_swallow_;
}
}

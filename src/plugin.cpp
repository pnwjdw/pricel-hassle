#include "sight.h"
#include "bell.hpp"
#include "hook.hpp"
#include "hud.hpp"
#include "library.hpp"
#include "menu.hpp"
#include "net.hpp"
#include "paths.hpp"
#include "viewport.hpp"
#include <dxgi.h>
#include <wrl/client.h>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <vector>

#ifndef _M_X64
#error Sight requires Windows x64
#endif

namespace {
using namespace sight;

struct Plugin {
    std::recursive_mutex guard;
    std::mutex events;
    std::vector<std::uint8_t> hits;
    std::unique_ptr<Library> library;
    std::unique_ptr<Viewport> viewport;
    Server server;
    Hud hud;
    Bell bell;
    HWND window = nullptr;
    WNDPROC original = nullptr;
    MenuState menu;
    std::string png_key;
    std::vector<std::uint8_t> png;
    HANDLE stop = nullptr;
    HANDLE worker = nullptr;
    ULONGLONG retry_at = 0;
    unsigned frame_failures = 0;
    bool stopping = false;
};

Plugin &plugin() {
    static auto *instance = new Plugin;
    return *instance;
}

void trace(const char *stage) noexcept {
    if (!GetEnvironmentVariableW(L"SIGHT_TRACE", nullptr, 0)) return;
    try { std::ofstream(data_directory() / L"sight.log", std::ios::app) << stage << '\n'; } catch (...) {}
}

void trace_error(const char *stage, const std::exception &e) noexcept {
    try {
        std::ofstream(data_directory() / L"sight.log", std::ios::app)
            << stage << ": " << e.what() << '\n';
    } catch (...) {}
}

HWND chain_window(IUnknown *chain) {
    Microsoft::WRL::ComPtr<IDXGISwapChain> typed;
    if (FAILED(chain->QueryInterface(IID_PPV_ARGS(&typed)))) return nullptr;
    DXGI_SWAP_CHAIN_DESC description{};
    if (FAILED(typed->GetDesc(&description))) return nullptr;
    return description.OutputWindow;
}

void push_state() {
    auto &p = plugin();
    if (!p.library) return;
    float hole = 0.0f;
    const auto *selected = p.library->selected_sight();
    if (selected) {
        hole = selected->hole;
        const std::string key = selected->id + "#" + std::to_string(p.library->revision);
        if (key != p.png_key) {
            p.png.clear();
            try {
                media::Asset asset = *selected;
                std::vector<std::uint8_t> png;
                if (media::encode_png(media::decode(asset), png)) {
                    p.png = std::move(png);
                    p.png_key = key;
                }
            } catch (const std::exception &e) {
                p.library->status = e.what();
            }
        }
    } else {
        p.png_key.clear();
        p.png.clear();
    }
    p.server.clear();
    if (!p.png.empty()) p.server.put("sight.png", p.png, "image/png");
    p.hud.apply(p.library->hud(p.server.port(), hole));
}

void detach_window() {
    auto &p = plugin();
    if (p.window && p.original) SetWindowLongPtrW(p.window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(p.original));
    p.window = nullptr;
    p.original = nullptr;
}

void reset_viewport() {
    auto &p = plugin();
    p.viewport.reset();
    p.frame_failures = 0;
    detach_window();
}

LRESULT CALLBACK window_proc(HWND window, UINT message, WPARAM wp, LPARAM lp) {
    auto &p = plugin();
    const auto original = p.original;
    try {
        std::lock_guard lock(p.guard);
        if (p.viewport && p.window == window && p.viewport->message(window, message, wp, lp)) return 0;
    } catch (const std::exception &e) {
        trace_error("window", e);
    } catch (...) {
        trace("window: unknown");
    }
    return CallWindowProcW(original ? original : DefWindowProcW, window, message, wp, lp);
}

DWORD WINAPI worker(void *module) {
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    auto &p = plugin();
    trace("Worker started");
    try {
        if (!p.server.start([](bool kill) {
                auto &state = plugin();
                std::lock_guard lock(state.events);
                state.hits.push_back(kill ? 1 : 0);
            })) {
            trace("Local server failed");
        }
        p.library->attach(push_state);
        p.hud.start(p.server.port(), [] { return !plugin().stopping; });
        trace(install_hooks() ? "Hooks installed" : "Hooks failed");
        while (WaitForSingleObject(p.stop, 16) == WAIT_TIMEOUT) {
            Sleep(8);
        }
    } catch (...) {
        trace("Worker crashed");
    }
    remove_hooks();
    p.hud.stop();
    p.server.stop();
    p.bell.close();
    if (SUCCEEDED(initialized)) CoUninitialize();
    FreeLibraryAndExitThread(static_cast<HMODULE>(module), 0);
}
}

namespace sight {

bool hook_frame(void *raw) {
    try {
        auto &p = plugin();
        if (p.stopping || !p.library) return false;
        if (GetTickCount64() < p.retry_at) return false;
        std::lock_guard lock(p.guard);
        auto *chain = static_cast<IUnknown *>(raw);
        if (!p.viewport) {
            const HWND window = chain_window(chain);
            if (!window) return false;
            p.viewport = Viewport::create(*p.library, p.menu, chain, static_cast<IUnknown *>(captured_queue()), window);
            if (!p.viewport) {
                p.retry_at = GetTickCount64() + 2000;
                return false;
            }
            p.window = window;
            p.original = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(
                window, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&window_proc)));
            p.frame_failures = 0;
            trace("Renderer attached");
        }
        const bool showing = p.viewport->visible();
        const bool drawn = p.viewport->frame();
        if (!showing) {
            p.frame_failures = 0;
            return drawn;
        }
        if (drawn) {
            p.frame_failures = 0;
            return true;
        }
        if (++p.frame_failures < 3) return false;
        trace("Frame failed");
        reset_viewport();
        p.retry_at = GetTickCount64() + 1000;
        return false;
    } catch (const std::exception &e) {
        trace_error("frame", e);
        return false;
    } catch (...) {
        trace("frame: unknown");
        return false;
    }
}

void hook_reset() {
    try {
        auto &p = plugin();
        std::lock_guard lock(p.guard);
        if (p.viewport) reset_viewport();
    } catch (const std::exception &e) {
        trace_error("reset", e);
    } catch (...) {
        trace("reset: unknown");
    }
}

void drain_events() {
    auto &p = plugin();
    std::lock_guard lock(p.events);
    if (p.hits.empty() || !p.library) return;
    const auto *bell = p.library->selected_bell();
    std::vector<std::uint8_t> hits;
    hits.swap(p.hits);
    if (!bell) return;
    const bool kill_only = p.library->settings.kill_only;
    const float volume = p.library->settings.volume;
    for (const auto hit : hits) {
        if (kill_only && !hit) continue;
        p.bell.play(bell->path, volume);
    }
}

}

extern "C" void InitializeASI() {
    try {
        auto &p = plugin();
        std::lock_guard lock(p.guard);
        if (p.worker || p.stopping) return;
        p.library = std::make_unique<Library>(data_directory());
        trace("ASI initialized");
        HMODULE reference = nullptr;
        if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                                reinterpret_cast<LPCWSTR>(&InitializeASI), &reference)) return;
        p.stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (p.stop) p.worker = CreateThread(nullptr, 0, worker, reference, 0, nullptr);
        if (!p.worker) {
            if (p.stop) CloseHandle(p.stop);
            p.stop = nullptr;
            FreeLibrary(reference);
        }
    } catch (...) {}
}

extern "C" int SightAttachGraphics(void *swapchain, void *direct_queue) {
    (void)direct_queue;
    return hook_frame(swapchain) || plugin().viewport != nullptr;
}

extern "C" int SightDrawFrame() {
    return plugin().viewport != nullptr;
}

extern "C" int SightWindowMessage(void *window, unsigned msg, uintptr_t wp, intptr_t lp) {
    try {
        auto &p = plugin();
        std::lock_guard lock(p.guard);
        return p.viewport && p.viewport->message(static_cast<HWND>(window), msg, wp, lp);
    } catch (...) { return 0; }
}

extern "C" void SightDetachGraphics() {
    try {
        auto &p = plugin();
        std::lock_guard lock(p.guard);
        reset_viewport();
        if (p.library) p.library->flush();
    } catch (...) {}
}

extern "C" void SightShutdown() {
    try {
        auto &p = plugin();
        HANDLE thread = nullptr;
        {
            std::lock_guard lock(p.guard);
            if (p.stopping) return;
            p.stopping = true;
            thread = p.worker;
            if (p.stop) SetEvent(p.stop);
        }
        if (thread) WaitForSingleObject(thread, INFINITE);
        std::lock_guard lock(p.guard);
        if (p.worker) CloseHandle(p.worker);
        if (p.stop) CloseHandle(p.stop);
        p.worker = p.stop = nullptr;
        reset_viewport();
        if (p.library) p.library->flush();
        p.library.reset();
        p.stopping = false;
    } catch (...) {}
}

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(module);
        InitializeASI();
    } else if (reason == DLL_PROCESS_DETACH && !reserved) {
        auto &p = plugin();
        if (p.stop) SetEvent(p.stop);
    }
    return TRUE;
}



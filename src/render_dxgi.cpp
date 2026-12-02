#include "renderer.hpp"

#include <imgui_impl_dx10.h>
#include <imgui_impl_dx11.h>
#include <d3d10_1.h>
#include <d3d11_1.h>
#include <wrl/client.h>

namespace sight {
namespace {
using Microsoft::WRL::ComPtr;

template<class Texture, class Desc, class Data, class Device, class View>
ImageView upload_image(Device *device, const media::Image &source, ComPtr<View> &image, UINT bind_flags) {
    if (!source.width || !source.height || source.width > 16384 || source.height > 16384 ||
        source.rgba.size() != static_cast<size_t>(source.width) * source.height * 4) return {};
    Desc desc{};
    desc.Width = source.width;
    desc.Height = source.height;
    desc.MipLevels = desc.ArraySize = desc.SampleDesc.Count = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BindFlags = bind_flags;
    Data data{source.rgba.data(), source.width * 4, 0};
    ComPtr<Texture> texture;
    ComPtr<View> next;
    if (FAILED(device->CreateTexture2D(&desc, &data, &texture)) ||
        FAILED(device->CreateShaderResourceView(texture.Get(), nullptr, &next))) return {};
    image.Swap(next);
    return {reinterpret_cast<ImTextureID>(image.Get()), static_cast<int>(source.width), static_cast<int>(source.height)};
}

template<class Texture, class Desc, class Device, class View>
bool backbuffer_view(IDXGISwapChain *chain, Device *device, ComPtr<View> &view, ImDrawData &data) {
    ComPtr<Texture> backbuffer;
    if (FAILED(chain->GetBuffer(0, IID_PPV_ARGS(&backbuffer))) ||
        FAILED(device->CreateRenderTargetView(backbuffer.Get(), nullptr, &view))) return false;
    Desc desc{};
    backbuffer->GetDesc(&desc);
    data.FramebufferScale = framebuffer_scale(data.DisplaySize, desc.Width, desc.Height);
    return true;
}

class Renderer10 final : public Renderer {
    ComPtr<IDXGISwapChain> chain_;
    ComPtr<ID3D10Device> device_;
    ComPtr<ID3D10StateBlock> state_;
    ComPtr<ID3D10ShaderResourceView> image_;
    HWND window_;
    const char *name_;
    bool initialized_ = false;

public:
    Renderer10(IDXGISwapChain *chain, ID3D10Device *device, HWND window, const char *name)
        : chain_(chain), device_(device), window_(window), name_(name) {}

    bool initialize() {
        D3D10_STATE_BLOCK_MASK mask{};
        if (FAILED(D3D10StateBlockMaskEnableAll(&mask)) ||
            FAILED(D3D10CreateStateBlock(device_.Get(), &mask, &state_))) return false;
        initialized_ = ImGui_ImplDX10_Init(device_.Get());
        return initialized_ && ImGui_ImplDX10_CreateDeviceObjects();
    }

    ~Renderer10() override { if (initialized_) ImGui_ImplDX10_Shutdown(); }
    const char *name() const noexcept override { return name_; }
    void *window() const noexcept override { return window_; }
    void new_frame() override { ImGui_ImplDX10_NewFrame(); }

    bool draw(ImDrawData *data) override {
        if (!data) return false;
        if (data->DisplaySize.x <= 0 || data->DisplaySize.y <= 0) return true;
        ComPtr<ID3D10RenderTargetView> target;
        if (!backbuffer_view<ID3D10Texture2D, D3D10_TEXTURE2D_DESC>(chain_.Get(), device_.Get(), target, *data) ||
            FAILED(state_->Capture())) return false;
        struct Restore {
            ID3D10StateBlock &state;
            ~Restore() {
                state.Apply();
                state.ReleaseAllDeviceObjects();
            }
        } restore{*state_.Get()};
        device_->SetPredication(nullptr, FALSE);
        device_->SOSetTargets(0, nullptr, nullptr);
        device_->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        ImGui_ImplDX10_RenderDrawData(data);
        return true;
    }

    ImageView upload(const media::Image &source) override {
        return upload_image<ID3D10Texture2D, D3D10_TEXTURE2D_DESC, D3D10_SUBRESOURCE_DATA>(
            device_.Get(), source, image_, D3D10_BIND_SHADER_RESOURCE);
    }
    void clear_image() override { image_.Reset(); }
};

class Renderer11 final : public Renderer {
    ComPtr<IDXGISwapChain> chain_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext1> context_;
    ComPtr<ID3DDeviceContextState> state_;
    ComPtr<ID3D11ShaderResourceView> image_;
    HWND window_;
    const char *name_;
    bool initialized_ = false;

public:
    Renderer11(IDXGISwapChain *chain, ID3D11Device *device, HWND window, const char *name)
        : chain_(chain), device_(device), window_(window), name_(name) {}

    bool initialize() {
        ComPtr<ID3D11Device1> device1;
        if (FAILED(device_.As(&device1))) return false;
        const auto level = device_->GetFeatureLevel();
        const UINT flags = device_->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED
            ? D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED : 0;
        if (FAILED(device1->CreateDeviceContextState(flags, &level, 1, D3D11_SDK_VERSION,
            __uuidof(ID3D11Device), nullptr, &state_))) return false;
        device1->GetImmediateContext1(&context_);
        initialized_ = ImGui_ImplDX11_Init(device_.Get(), context_.Get());
        return initialized_ && ImGui_ImplDX11_CreateDeviceObjects();
    }

    ~Renderer11() override { if (initialized_) ImGui_ImplDX11_Shutdown(); }
    const char *name() const noexcept override { return name_; }
    void *window() const noexcept override { return window_; }
    void new_frame() override { ImGui_ImplDX11_NewFrame(); }

    bool draw(ImDrawData *data) override {
        if (!data) return false;
        if (data->DisplaySize.x <= 0 || data->DisplaySize.y <= 0) return true;
        ComPtr<ID3D11RenderTargetView> target;
        if (!backbuffer_view<ID3D11Texture2D, D3D11_TEXTURE2D_DESC>(chain_.Get(), device_.Get(), target, *data)) return false;
        struct Restore {
            ID3D11DeviceContext1 &context;
            ComPtr<ID3DDeviceContextState> previous;
            ~Restore() {
                context.OMSetRenderTargets(0, nullptr, nullptr);
                context.SwapDeviceContextState(previous.Get(), nullptr);
            }
        } restore{*context_.Get(), {}};
        context_->SwapDeviceContextState(state_.Get(), &restore.previous);
        context_->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        ImGui_ImplDX11_RenderDrawData(data);
        return true;
    }

    ImageView upload(const media::Image &source) override {
        return upload_image<ID3D11Texture2D, D3D11_TEXTURE2D_DESC, D3D11_SUBRESOURCE_DATA>(
            device_.Get(), source, image_, D3D11_BIND_SHADER_RESOURCE);
    }
    void clear_image() override { image_.Reset(); }
};
}

std::unique_ptr<Renderer> create_dxgi(IUnknown *unknown, void *window_override) {
    ComPtr<IDXGISwapChain> chain;
    if (!unknown || FAILED(unknown->QueryInterface(IID_PPV_ARGS(&chain)))) return {};
    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(chain->GetDesc(&desc))) return {};
    HWND window = window_override ? static_cast<HWND>(window_override) : desc.OutputWindow;
    if (!window) return {};
    ComPtr<ID3D10Device> device10;
    ComPtr<ID3D11Device> device11;
    if (!window_override) chain->GetDevice(IID_PPV_ARGS(&device10));
    chain->GetDevice(IID_PPV_ARGS(&device11));
    const bool shared_api = device10 && device11 && device11->GetFeatureLevel() <= D3D_FEATURE_LEVEL_10_1;
    if (device11) {
        auto renderer = std::make_unique<Renderer11>(chain.Get(), device11.Get(), window,
                                                      shared_api ? "DirectX 10/11" : "DirectX 11");
        if (renderer->initialize()) return renderer;
        if (!shared_api) return {};
    }
    if (device10) {
        auto renderer = std::make_unique<Renderer10>(chain.Get(), device10.Get(), window,
                                                      shared_api ? "DirectX 10/11" : "DirectX 10");
        if (renderer->initialize()) return renderer;
    }
    return {};
}
}

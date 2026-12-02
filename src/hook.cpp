#include "hook.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

namespace sight {
namespace {

using Microsoft::WRL::ComPtr;

constexpr unsigned present_slot = 8;
constexpr unsigned resize_slot = 13;
constexpr unsigned present1_slot = 22;
constexpr unsigned execute_slot = 10;
constexpr auto class_name = L"SightHookWindow";

using PresentFn = HRESULT(__stdcall *)(IDXGISwapChain *, UINT, UINT);
using Present1Fn = HRESULT(__stdcall *)(IDXGISwapChain1 *, const DXGI_PRESENT_PARAMETERS *);
using ResizeFn = HRESULT(__stdcall *)(IDXGISwapChain *, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ExecuteFn = void(__stdcall *)(ID3D12CommandQueue *, UINT, ID3D12CommandList *const *);

ComPtr<IDXGISwapChain> dummy_chain;
ComPtr<ID3D11Device> dummy_device;
ComPtr<ID3D11DeviceContext> dummy_context;
ComPtr<ID3D12Device> dummy_device12;
ComPtr<ID3D12CommandQueue> dummy_queue;
void **chain_vtable = nullptr;
void **queue_vtable = nullptr;
PresentFn real_present = nullptr;
Present1Fn real_present1 = nullptr;
ResizeFn real_resize = nullptr;
ExecuteFn real_execute = nullptr;
ID3D12CommandQueue *queue_captured = nullptr;
HWND dummy_window = nullptr;
HMODULE owner = nullptr;
bool installed = false;
thread_local bool inside = false;

bool replace_slot(void **table, unsigned slot, void *replacement, void *&original) {
    DWORD previous = 0;
    if (!VirtualProtect(&table[slot], sizeof(void *), PAGE_READWRITE, &previous)) return false;
    original = table[slot];
    table[slot] = replacement;
    VirtualProtect(&table[slot], sizeof(void *), previous, &previous);
    FlushInstructionCache(GetCurrentProcess(), &table[slot], sizeof(void *));
    return true;
}

void restore_slot(void **table, unsigned slot, void *original) {
    if (!table || !original) return;
    DWORD previous = 0;
    if (!VirtualProtect(&table[slot], sizeof(void *), PAGE_READWRITE, &previous)) return;
    table[slot] = original;
    VirtualProtect(&table[slot], sizeof(void *), previous, &previous);
    FlushInstructionCache(GetCurrentProcess(), &table[slot], sizeof(void *));
}

HRESULT __stdcall hook_present(IDXGISwapChain *self, UINT sync, UINT flags) {
    if (inside) return real_present(self, sync, flags);
    inside = true;
    if (self != dummy_chain.Get()) hook_frame(self);
    const HRESULT result = real_present(self, sync, flags);
    inside = false;
    return result;
}

HRESULT __stdcall hook_present1(IDXGISwapChain1 *self, const DXGI_PRESENT_PARAMETERS *params) {
    if (inside) return real_present1(self, params);
    inside = true;
    if (self != dummy_chain.Get()) hook_frame(self);
    const HRESULT result = real_present1(self, params);
    inside = false;
    return result;
}

HRESULT __stdcall hook_resize(IDXGISwapChain *self, UINT count, UINT width, UINT height,
                              DXGI_FORMAT format, UINT flags) {
    if (!inside) hook_reset();
    return real_resize(self, count, width, height, format, flags);
}

void __stdcall hook_execute(ID3D12CommandQueue *self, UINT count, ID3D12CommandList *const *lists) {
    if (self->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT &&
        self != static_cast<ID3D12CommandQueue *>(queue_captured)) {
        self->AddRef();
        auto *previous = queue_captured;
        queue_captured = self;
        if (previous && previous != self) previous->Release();
    }
    real_execute(self, count, lists);
}

bool create_dummy() {
    WNDCLASSEXW type{sizeof(WNDCLASSEXW)};
    type.style = CS_HREDRAW | CS_VREDRAW;
    type.lpfnWndProc = DefWindowProcW;
    type.hInstance = owner;
    type.lpszClassName = class_name;
    RegisterClassExW(&type);
    dummy_window = CreateWindowExW(0, class_name, L"sight", WS_POPUP, 0, 0, 8, 8,
                                   nullptr, nullptr, owner, nullptr);
    if (!dummy_window) return false;

    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;

    const D3D_FEATURE_LEVEL wanted[] = {D3D_FEATURE_LEVEL_11_0};
    if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, wanted,
                                 1, D3D11_SDK_VERSION, &dummy_device,
                                 nullptr, &dummy_context))) return false;

    ComPtr<IDXGIFactory2> factory2;
    if (FAILED(factory.As(&factory2))) return false;
    DXGI_SWAP_CHAIN_DESC1 description{};
    description.Width = 8;
    description.Height = 8;
    description.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    description.SampleDesc.Count = 1;
    description.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    description.BufferCount = 2;
    description.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> chain;
    if (FAILED(factory2->CreateSwapChainForHwnd(dummy_device.Get(), dummy_window, &description,
                                                nullptr, nullptr, &chain))) return false;
    if (FAILED(chain.As(&dummy_chain))) return false;
    chain_vtable = *reinterpret_cast<void ***>(dummy_chain.Get());
    return true;
}

bool create_dummy_queue() {
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&dummy_device12))))
        return false;
    D3D12_COMMAND_QUEUE_DESC description{};
    description.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(dummy_device12->CreateCommandQueue(&description, IID_PPV_ARGS(&dummy_queue)))) return false;
    queue_vtable = *reinterpret_cast<void ***>(dummy_queue.Get());
    return true;
}

}

void *captured_queue() {
    return queue_captured;
}

bool install_hooks() {
    if (installed) return true;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                            reinterpret_cast<LPCWSTR>(&install_hooks), &owner)) return false;
    if (!create_dummy()) return remove_hooks(), false;
    if (!replace_slot(chain_vtable, present_slot, reinterpret_cast<void *>(&hook_present),
                      reinterpret_cast<void *&>(real_present)) ||
        !replace_slot(chain_vtable, resize_slot, reinterpret_cast<void *>(&hook_resize),
                      reinterpret_cast<void *&>(real_resize)))
        return remove_hooks(), false;
    replace_slot(chain_vtable, present1_slot, reinterpret_cast<void *>(&hook_present1),
                 reinterpret_cast<void *&>(real_present1));
    if (create_dummy_queue())
        replace_slot(queue_vtable, execute_slot, reinterpret_cast<void *>(&hook_execute),
                     reinterpret_cast<void *&>(real_execute));
    installed = true;
    return true;
}

void remove_hooks() {
    if (chain_vtable) {
        restore_slot(chain_vtable, present_slot, reinterpret_cast<void *>(real_present));
        restore_slot(chain_vtable, resize_slot, reinterpret_cast<void *>(real_resize));
        restore_slot(chain_vtable, present1_slot, reinterpret_cast<void *>(real_present1));
    }
    if (queue_vtable) restore_slot(queue_vtable, execute_slot, reinterpret_cast<void *>(real_execute));
    chain_vtable = queue_vtable = nullptr;
    real_present = nullptr;
    real_present1 = nullptr;
    real_resize = nullptr;
    real_execute = nullptr;
    installed = false;
    if (queue_captured) {
        queue_captured->Release();
        queue_captured = nullptr;
    }
    dummy_queue.Reset();
    dummy_device12.Reset();
    dummy_chain.Reset();
    dummy_context.Reset();
    dummy_device.Reset();
    if (dummy_window) DestroyWindow(dummy_window);
    dummy_window = nullptr;
    if (owner) {
        UnregisterClassW(class_name, owner);
        FreeLibrary(owner);
        owner = nullptr;
    }
}

}

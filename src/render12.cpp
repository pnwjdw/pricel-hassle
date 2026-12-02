#include "renderer.hpp"
#include <backends/imgui_impl_dx12.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <array>
#include <cstring>
#include <stdexcept>
#include <vector>

namespace sight {
namespace {

using Microsoft::WRL::ComPtr;
constexpr unsigned descriptor_count = 128;

D3D12_RESOURCE_BARRIER transition(ID3D12Resource *resource, D3D12_RESOURCE_STATES from,
                                  D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, from, to};
    return barrier;
}

struct Frame {
    ComPtr<ID3D12CommandAllocator> allocator;
    UINT64 submitted = 0;
};

class DirectX12 final : public Renderer {
public:
    ~DirectX12() override {
        if (fence_ && queue_ && last_submission_) wait(last_submission_);
        if (initialized_) ImGui_ImplDX12_Shutdown();
        if (wake_) CloseHandle(wake_);
    }

    bool initialize(IUnknown *swap, IUnknown *direct) {
        if (!swap || !direct || FAILED(swap->QueryInterface(IID_PPV_ARGS(&chain_))) ||
            FAILED(direct->QueryInterface(IID_PPV_ARGS(&queue_))) ||
            queue_->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT ||
            FAILED(chain_->GetDevice(IID_PPV_ARGS(&device_)))) return false;
        ComPtr<IUnknown> queue_device, chain_device;
        if (FAILED(queue_->GetDevice(IID_PPV_ARGS(&queue_device))) || FAILED(device_.As(&chain_device)) ||
            queue_device.Get() != chain_device.Get()) return false;

        DXGI_SWAP_CHAIN_DESC desc{};
        if (FAILED(chain_->GetDesc(&desc)) || !desc.OutputWindow || desc.BufferCount < 2 ||
            desc.BufferCount > DXGI_MAX_SWAP_CHAIN_BUFFERS || desc.SampleDesc.Count != 1) return false;
        window_ = desc.OutputWindow;
        if (!create_heap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, desc.BufferCount, false, rtvs_) ||
            !create_heap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, descriptor_count, true, srvs_) ||
            !(wake_ = CreateEventW(nullptr, FALSE, FALSE, nullptr)) ||
            FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)))) return false;
        rtv_stride_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        srv_stride_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        frames_.resize(desc.BufferCount);
        buffers_.resize(desc.BufferCount);
        for (unsigned i = 0; i < desc.BufferCount; ++i) {
            if (FAILED(chain_->GetBuffer(i, IID_PPV_ARGS(&buffers_[i]))) ||
                FAILED(device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                       IID_PPV_ARGS(&frames_[i].allocator)))) return false;
            device_->CreateRenderTargetView(buffers_[i].Get(), nullptr, rtv(i));
        }
        if (FAILED(device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, frames_[0].allocator.Get(),
                                               nullptr, IID_PPV_ARGS(&list_))) || FAILED(list_->Close())) return false;
        ImGui_ImplDX12_InitInfo info;
        info.Device = device_.Get();
        info.CommandQueue = queue_.Get();
        info.NumFramesInFlight = static_cast<int>(frames_.size());
        info.RTVFormat = buffers_[0]->GetDesc().Format;
        info.SrvDescriptorHeap = srvs_.Get();
        info.UserData = this;
        info.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo *i, D3D12_CPU_DESCRIPTOR_HANDLE *cpu,
                                       D3D12_GPU_DESCRIPTOR_HANDLE *gpu) {
            static_cast<DirectX12 *>(i->UserData)->allocate_descriptor(*cpu, *gpu);
        };
        info.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo *i, D3D12_CPU_DESCRIPTOR_HANDLE cpu,
                                      D3D12_GPU_DESCRIPTOR_HANDLE) {
            auto &self = *static_cast<DirectX12 *>(i->UserData);
            const auto offset = cpu.ptr - self.srvs_->GetCPUDescriptorHandleForHeapStart().ptr;
            const auto slot = offset / self.srv_stride_;
            if (slot > 0 && slot < self.used_.size()) self.used_[slot] = false;
        };
        initialized_ = ImGui_ImplDX12_Init(&info);
        return initialized_ && ImGui_ImplDX12_CreateDeviceObjects();
    }

    const char *name() const noexcept override { return "DirectX 12"; }
    void *window() const noexcept override { return window_; }
    void new_frame() override { ImGui_ImplDX12_NewFrame(); }

    bool draw(ImDrawData *data) override {
        if (!data) return false;
        if (data->DisplaySize.x <= 0 || data->DisplaySize.y <= 0) return true;
        const unsigned index = chain_->GetCurrentBackBufferIndex();
        if (index >= buffers_.size() || !begin()) return false;
        auto *buffer = buffers_[index].Get();
        const auto desc = buffer->GetDesc();
        data->FramebufferScale = framebuffer_scale(data->DisplaySize, static_cast<unsigned>(desc.Width), desc.Height);
        auto barrier = transition(buffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list_->ResourceBarrier(1, &barrier);
        const auto target = rtv(index);
        list_->OMSetRenderTargets(1, &target, FALSE, nullptr);
        ID3D12DescriptorHeap *heap = srvs_.Get();
        list_->SetDescriptorHeaps(1, &heap);
        ImGui_ImplDX12_RenderDrawData(data, list_.Get());
        barrier = transition(buffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        list_->ResourceBarrier(1, &barrier);
        if (!submit()) return false;
        frame_ = (frame_ + 1) % frames_.size();
        return true;
    }

    ImageView upload(const media::Image &image) override {
        if (!image.width || !image.height || image.width > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            image.height > D3D12_REQ_TEXTURE2D_U_OR_V_DIMENSION ||
            image.rgba.size() != static_cast<size_t>(image.width) * image.height * 4) return {};
        D3D12_RESOURCE_DESC texture_desc{};
        texture_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        texture_desc.Width = image.width;
        texture_desc.Height = image.height;
        texture_desc.DepthOrArraySize = texture_desc.MipLevels = 1;
        texture_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        texture_desc.SampleDesc.Count = 1;
        ComPtr<ID3D12Resource> texture, staging;
        if (!create_resource(texture_desc, D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_STATE_COPY_DEST, texture)) return {};
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT64 total_bytes{};
        device_->GetCopyableFootprints(&texture_desc, 0, 1, 0, &footprint, nullptr, nullptr, &total_bytes);
        D3D12_RESOURCE_DESC buffer_desc{};
        buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer_desc.Width = total_bytes;
        buffer_desc.Height = buffer_desc.DepthOrArraySize = buffer_desc.MipLevels = 1;
        buffer_desc.SampleDesc.Count = 1;
        buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (!create_resource(buffer_desc, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ, staging)) return {};
        void *mapped = nullptr;
        D3D12_RANGE no_read{};
        if (FAILED(staging->Map(0, &no_read, &mapped))) return {};
        const size_t row_bytes = static_cast<size_t>(image.width) * 4;
        auto *first = static_cast<unsigned char *>(mapped) + footprint.Offset;
        for (unsigned y = 0; y < image.height; ++y)
            std::memcpy(first + static_cast<size_t>(y) * footprint.Footprint.RowPitch,
                        image.rgba.data() + y * row_bytes, row_bytes);
        staging->Unmap(0, nullptr);
        if (!begin()) return {};
        D3D12_TEXTURE_COPY_LOCATION dst{}, src{};
        dst.pResource = texture.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.pResource = staging.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint = footprint;
        list_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        auto barrier = transition(texture.Get(), D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        list_->ResourceBarrier(1, &barrier);
        if (!submit() || !wait(last_submission_)) return {};
        device_->CreateShaderResourceView(texture.Get(), nullptr, srvs_->GetCPUDescriptorHandleForHeapStart());
        image_ = std::move(texture);
        return {static_cast<ImTextureID>(srvs_->GetGPUDescriptorHandleForHeapStart().ptr),
                static_cast<int>(image.width), static_cast<int>(image.height)};
    }

    void clear_image() override {
        if (image_ && wait(last_submission_)) image_.Reset();
    }

private:
    bool create_heap(D3D12_DESCRIPTOR_HEAP_TYPE type, unsigned count, bool visible,
                     ComPtr<ID3D12DescriptorHeap> &heap) {
        D3D12_DESCRIPTOR_HEAP_DESC desc{};
        desc.Type = type;
        desc.NumDescriptors = count;
        desc.Flags = visible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        return SUCCEEDED(device_->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap)));
    }

    bool create_resource(const D3D12_RESOURCE_DESC &desc, D3D12_HEAP_TYPE type,
                         D3D12_RESOURCE_STATES state, ComPtr<ID3D12Resource> &out) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = type;
        heap.CreationNodeMask = heap.VisibleNodeMask = 1;
        return SUCCEEDED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, state,
                                                         nullptr, IID_PPV_ARGS(&out)));
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rtv(size_t slot) const {
        auto handle = rtvs_->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += slot * rtv_stride_;
        return handle;
    }

    void allocate_descriptor(D3D12_CPU_DESCRIPTOR_HANDLE &cpu, D3D12_GPU_DESCRIPTOR_HANDLE &gpu) {
        for (size_t i = 1; i < used_.size(); ++i) {
            if (used_[i]) continue;
            used_[i] = true;
            cpu = srvs_->GetCPUDescriptorHandleForHeapStart();
            gpu = srvs_->GetGPUDescriptorHandleForHeapStart();
            cpu.ptr += i * srv_stride_;
            gpu.ptr += i * srv_stride_;
            return;
        }
        throw std::runtime_error("No free DirectX 12 font descriptors");
    }

    bool wait(UINT64 value) const {
        UINT64 completed = fence_->GetCompletedValue();
        if (completed >= value) return true;
        if (!wake_ || FAILED(fence_->SetEventOnCompletion(value, wake_))) return false;
        return WaitForSingleObject(wake_, 2000) == WAIT_OBJECT_0;
    }

    bool begin() {
        auto &frame = frames_[frame_];
        return !failed_ && wait(frame.submitted) && SUCCEEDED(frame.allocator->Reset()) &&
               SUCCEEDED(list_->Reset(frame.allocator.Get(), nullptr));
    }

    bool submit() {
        if (FAILED(list_->Close())) { failed_ = true; return false; }
        ID3D12CommandList *commands = list_.Get();
        queue_->ExecuteCommandLists(1, &commands);
        const UINT64 next = last_submission_ + 1;
        if (FAILED(queue_->Signal(fence_.Get(), next))) { failed_ = true; return false; }
        frames_[frame_].submitted = last_submission_ = next;
        return true;
    }

    HWND window_{};
    ComPtr<IDXGISwapChain3> chain_;
    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12GraphicsCommandList> list_;
    ComPtr<ID3D12Fence> fence_;
    ComPtr<ID3D12DescriptorHeap> rtvs_, srvs_;
    ComPtr<ID3D12Resource> image_;
    std::vector<ComPtr<ID3D12Resource>> buffers_;
    std::vector<Frame> frames_;
    std::array<bool, descriptor_count> used_{};
    UINT rtv_stride_{}, srv_stride_{};
    HANDLE wake_{};
    size_t frame_{};
    UINT64 last_submission_{};
    bool initialized_{}, failed_{};
};

}

std::unique_ptr<Renderer> create_dx12(IUnknown *swapchain, IUnknown *direct_queue) {
    auto renderer = std::make_unique<DirectX12>();
    if (!renderer->initialize(swapchain, direct_queue)) return nullptr;
    return renderer;
}

}

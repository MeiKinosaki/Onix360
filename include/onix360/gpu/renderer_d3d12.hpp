#pragma once
#include "onix360/gpu/renderer_interface.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace onix360::gpu {

// D3D12 frame-upload backend with optional Win32 DXGI swap-chain presentation.
// It owns a native device, direct queue, command allocator/list, fence, upload
// texture, and (when requested) a flip-discard window swap chain. Xenos shader
// and pipeline translation remain separate implementation stages.
class Direct3D12RendererBackend final : public IRendererBackend {
public:
    Direct3D12RendererBackend() = default;
    Direct3D12RendererBackend(const Direct3D12RendererBackend&) = delete;
    Direct3D12RendererBackend& operator=(const Direct3D12RendererBackend&) = delete;

    ~Direct3D12RendererBackend() override {
        (void)wait_for_gpu();
        release_swap_chain();
        if (fence_event_) CloseHandle(fence_event_);
    }

    [[nodiscard]] RendererBackend backend() const noexcept override {
        return RendererBackend::Direct3D12;
    }

    [[nodiscard]] bool initialize(std::uint32_t width,
                                  std::uint32_t height) override {
        if (width == 0 || height == 0 || width > 1920 || height > 1080)
            return false;
        (void)wait_for_gpu();
        release_swap_chain();
        if (fence_event_) {
            CloseHandle(fence_event_);
            fence_event_ = nullptr;
        }
        texture_.Reset();
        upload_.Reset();
        fence_.Reset();
        command_list_.Reset();
        allocator_.Reset();
        queue_.Reset();
        device_.Reset();
        width_ = height_ = 0;
        fence_value_ = 0;
        present_count_ = 0;

        if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0,
                                     IID_PPV_ARGS(&device_))))
            return false;

        D3D12_COMMAND_QUEUE_DESC queue_desc{};
        queue_desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (FAILED(device_->CreateCommandQueue(&queue_desc, IID_PPV_ARGS(&queue_))))
            return false;
        if (FAILED(device_->CreateCommandAllocator(
                D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator_))))
            return false;
        if (FAILED(device_->CreateCommandList(
                0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator_.Get(), nullptr,
                IID_PPV_ARGS(&command_list_))))
            return false;
        if (FAILED(command_list_->Close())) return false;
        if (FAILED(device_->CreateFence(0, D3D12_FENCE_FLAG_NONE,
                                        IID_PPV_ARGS(&fence_))))
            return false;
        fence_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (!fence_event_) return false;

        D3D12_HEAP_PROPERTIES default_heap{};
        default_heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        default_heap.CreationNodeMask = 1;
        default_heap.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC texture_desc{};
        texture_desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        texture_desc.Width = width;
        texture_desc.Height = height;
        texture_desc.DepthOrArraySize = 1;
        texture_desc.MipLevels = 1;
        texture_desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        texture_desc.SampleDesc.Count = 1;
        texture_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        if (FAILED(device_->CreateCommittedResource(
                &default_heap, D3D12_HEAP_FLAG_NONE, &texture_desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&texture_))))
            return false;

        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT rows = 0;
        UINT64 row_size = 0;
        UINT64 upload_size = 0;
        device_->GetCopyableFootprints(&texture_desc, 0, 1, 0,
                                       &footprint, &rows, &row_size,
                                       &upload_size);
        if (rows != height || footprint.Footprint.RowPitch < width * 4U ||
            upload_size == 0)
            return false;

        D3D12_HEAP_PROPERTIES upload_heap{};
        upload_heap.Type = D3D12_HEAP_TYPE_UPLOAD;
        upload_heap.CreationNodeMask = 1;
        upload_heap.VisibleNodeMask = 1;
        D3D12_RESOURCE_DESC buffer_desc{};
        buffer_desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer_desc.Width = upload_size;
        buffer_desc.Height = 1;
        buffer_desc.DepthOrArraySize = 1;
        buffer_desc.MipLevels = 1;
        buffer_desc.SampleDesc.Count = 1;
        buffer_desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device_->CreateCommittedResource(
                &upload_heap, D3D12_HEAP_FLAG_NONE, &buffer_desc,
                D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                IID_PPV_ARGS(&upload_))))
            return false;

        width_ = width;
        height_ = height;
        footprint_ = footprint;
        upload_size_ = upload_size;
        return true;
    }

    // The HWND must remain alive until this renderer is destroyed.
    [[nodiscard]] bool initialize_for_window(HWND window, std::uint32_t width,
                                             std::uint32_t height) {
        if (!window || !initialize(width, height)) return false;
        window_ = window;
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory_)))) {
            release_swap_chain();
            return false;
        }
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = kSwapBufferCount;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        Microsoft::WRL::ComPtr<IDXGISwapChain1> swap_chain;
        if (FAILED(factory_->CreateSwapChainForHwnd(
                queue_.Get(), window, &desc, nullptr, nullptr, &swap_chain)) ||
            FAILED(swap_chain.As(&swap_chain_)) ||
            FAILED(factory_->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER)) ||
            !acquire_back_buffers()) {
            release_swap_chain();
            return false;
        }
        return true;
    }

    [[nodiscard]] bool resize(std::uint32_t width, std::uint32_t height) {
        if (!swap_chain_ || width == 0 || height == 0 || !window_ ||
            !wait_for_gpu()) return false;
        // Recreate the upload texture and swap chain together so their
        // dimensions can never diverge after a window resize.
        return initialize_for_window(window_, width, height);
    }

    [[nodiscard]] bool has_swap_chain() const noexcept {
        return static_cast<bool>(swap_chain_);
    }

    [[nodiscard]] bool present(RendererFrameView frame) override {
        if (!device_ || !queue_ || !command_list_ || !allocator_ ||
            !texture_ || !upload_ || frame.width != width_ ||
            frame.height != height_ ||
            frame.rgba8.size() != static_cast<std::size_t>(width_) * height_)
            return false;
        if (!wait_for_gpu()) return false;

        void* mapped = nullptr;
        const D3D12_RANGE read_range{0, 0};
        if (FAILED(upload_->Map(0, &read_range, &mapped)) || !mapped)
            return false;
        auto* destination = static_cast<std::uint8_t*>(mapped);
        const auto* source = reinterpret_cast<const std::uint8_t*>(
            frame.rgba8.data());
        const std::size_t source_pitch = static_cast<std::size_t>(width_) * 4U;
        for (std::uint32_t y = 0; y < height_; ++y) {
            std::copy_n(source + static_cast<std::size_t>(y) * source_pitch,
                        source_pitch,
                        destination + static_cast<std::size_t>(y) *
                            footprint_.Footprint.RowPitch);
        }
        const D3D12_RANGE written_range{
            0, static_cast<SIZE_T>(upload_size_)};
        upload_->Unmap(0, &written_range);

        if (FAILED(allocator_->Reset()) ||
            FAILED(command_list_->Reset(allocator_.Get(), nullptr)))
            return false;

        D3D12_TEXTURE_COPY_LOCATION destination_location{};
        destination_location.pResource = texture_.Get();
        destination_location.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        destination_location.SubresourceIndex = 0;
        D3D12_TEXTURE_COPY_LOCATION source_location{};
        source_location.pResource = upload_.Get();
        source_location.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        source_location.PlacedFootprint = footprint_;
        command_list_->CopyTextureRegion(&destination_location, 0, 0, 0,
                                         &source_location, nullptr);
        if (swap_chain_) {
            const UINT index = swap_chain_->GetCurrentBackBufferIndex();
            if (index >= back_buffers_.size() || !back_buffers_[index])
                return false;
            D3D12_RESOURCE_BARRIER to_source{};
            to_source.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            to_source.Transition.pResource = texture_.Get();
            to_source.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            to_source.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            to_source.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            D3D12_RESOURCE_BARRIER back_to_copy{};
            back_to_copy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            back_to_copy.Transition.pResource = back_buffers_[index].Get();
            back_to_copy.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            back_to_copy.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
            back_to_copy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            command_list_->ResourceBarrier(1, &to_source);
            command_list_->ResourceBarrier(1, &back_to_copy);
            command_list_->CopyResource(back_buffers_[index].Get(), texture_.Get());
            D3D12_RESOURCE_BARRIER restore[2]{};
            restore[0] = to_source;
            restore[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
            restore[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            restore[1] = back_to_copy;
            restore[1].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            restore[1].Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
            command_list_->ResourceBarrier(2, restore);
        }
        if (FAILED(command_list_->Close())) return false;
        ID3D12CommandList* lists[] = {command_list_.Get()};
        queue_->ExecuteCommandLists(1, lists);
        if (!signal_and_wait()) return false;
        if (swap_chain_ && FAILED(swap_chain_->Present(1, 0))) return false;
        ++present_count_;
        return true;
    }

    [[nodiscard]] std::uint64_t present_count() const noexcept {
        return present_count_;
    }

private:
    static constexpr UINT kSwapBufferCount = 2;

    [[nodiscard]] bool acquire_back_buffers() {
        if (!swap_chain_ || !device_) return false;
        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
        heap_desc.NumDescriptors = kSwapBufferCount;
        heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        if (FAILED(device_->CreateDescriptorHeap(&heap_desc,
                                                  IID_PPV_ARGS(&rtv_heap_))))
            return false;
        const UINT increment = device_->GetDescriptorHandleIncrementSize(
            D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        auto handle = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        for (UINT i = 0; i < kSwapBufferCount; ++i) {
            if (FAILED(swap_chain_->GetBuffer(i, IID_PPV_ARGS(&back_buffers_[i]))))
                return false;
            device_->CreateRenderTargetView(back_buffers_[i].Get(), nullptr, handle);
            handle.ptr += increment;
        }
        return true;
    }

    void release_swap_chain() noexcept {
        for (auto& buffer : back_buffers_) buffer.Reset();
        rtv_heap_.Reset();
        swap_chain_.Reset();
        factory_.Reset();
        window_ = nullptr;
    }

    [[nodiscard]] bool wait_for_gpu() noexcept {
        if (!queue_ || !fence_ || !fence_event_ || fence_value_ == 0)
            return true;
        const UINT64 completed = fence_->GetCompletedValue();
        // D3D12 uses UINT64_MAX as the fence value when the device has been
        // removed. Treat it as a hard synchronization failure; otherwise the
        // allocator could be reset while the GPU is no longer executing work.
        if (completed == UINT64_MAX) return false;
        if (completed >= fence_value_) return true;
        if (FAILED(fence_->SetEventOnCompletion(fence_value_, fence_event_)))
            return false;
        if (WaitForSingleObject(fence_event_, INFINITE) != WAIT_OBJECT_0)
            return false;
        return fence_->GetCompletedValue() != UINT64_MAX;
    }

    [[nodiscard]] bool signal_and_wait() noexcept {
        ++fence_value_;
        if (FAILED(queue_->Signal(fence_.Get(), fence_value_))) return false;
        return wait_for_gpu();
    }

    Microsoft::WRL::ComPtr<ID3D12Device> device_{};
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue_{};
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator_{};
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> command_list_{};
    Microsoft::WRL::ComPtr<ID3D12Fence> fence_{};
    Microsoft::WRL::ComPtr<ID3D12Resource> texture_{};
    Microsoft::WRL::ComPtr<ID3D12Resource> upload_{};
    Microsoft::WRL::ComPtr<IDXGIFactory4> factory_{};
    Microsoft::WRL::ComPtr<IDXGISwapChain3> swap_chain_{};
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtv_heap_{};
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kSwapBufferCount> back_buffers_{};
    HWND window_{};
    HANDLE fence_event_{};
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint_{};
    UINT64 upload_size_{};
    UINT64 fence_value_{};
    std::uint32_t width_{};
    std::uint32_t height_{};
    std::uint64_t present_count_{};
};

} // namespace onix360::gpu
#endif

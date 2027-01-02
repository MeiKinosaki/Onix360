#pragma once
#include "onix360/gpu/renderer_interface.hpp"
#include "onix360/gpu/d3d12_synchronization_guard.hpp"
#include "onix360/gpu/d3d12_fence_wait_policy.hpp"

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
#include <utility>

namespace onix360::gpu {

// D3D12 frame-upload backend with optional DXGI HWND presentation. It owns
// the native device, direct queue, command allocator/list, fence, upload texture
// and (when requested) a flip-model swap chain. Xenos shader translation remains separate.
class Direct3D12RendererBackend final : public IRendererBackend {
public:
    Direct3D12RendererBackend() = default;
    Direct3D12RendererBackend(const Direct3D12RendererBackend&) = delete;
    Direct3D12RendererBackend& operator=(const Direct3D12RendererBackend&) = delete;

    ~Direct3D12RendererBackend() override {
        if (!reset()) {
            // If the queue cannot be proven idle, releasing command resources
            // from member destructors could free objects still referenced by
            // submitted GPU work. Deliberately detach them as a last-resort
            // safety measure; this exceptional device-loss path may leak.
            abandon_unreleasable_resources();
        }
    }

    [[nodiscard]] bool reset() noexcept {
        if (synchronization_guard_.failed()) return false;
        if (!synchronization_guard_.observe_wait(wait_for_gpu())) {
            // Reset would release resources that may still be referenced by
            // submitted work. Latch the failure and preserve every GPU object.
            synchronization_guard_.latch_failure();
            return false;
        }
        release_swap_chain_resources();
        texture_.Reset();
        upload_.Reset();
        fence_.Reset();
        command_list_.Reset();
        allocator_.Reset();
        queue_.Reset();
        device_.Reset();
        if (fence_event_) {
            CloseHandle(fence_event_);
            fence_event_ = nullptr;
        }
        presentation_window_ = nullptr;
        presentation_width_ = presentation_height_ = 0;
        width_ = height_ = 0;
        fence_value_ = 0;
        upload_size_ = 0;
        footprint_ = {};
        present_count_ = 0;
        return true;
    }

    [[nodiscard]] RendererBackend backend() const noexcept override {
        return RendererBackend::Direct3D12;
    }

    [[nodiscard]] bool initialize(std::uint32_t width,
                                  std::uint32_t height) override {
        if (width == 0 || height == 0 || width > 1920 || height > 1080)
            return false;
        // Never release command resources while the queue may still be using
        // them. If synchronization fails (including device removal), preserve
        // the current objects and let the caller report initialization failure.
        if (synchronization_guard_.failed() || !synchronization_guard_.observe_wait(wait_for_gpu())) {
            // Once queue completion can no longer be proven, do not reset or
            // release resources that may still be referenced by submitted work.
            synchronization_guard_.latch_failure();
            return false;
        }
        if (fence_event_) {
            CloseHandle(fence_event_);
            fence_event_ = nullptr;
        }
        for (auto& buffer : back_buffers_) buffer.Reset();
        swap_chain_.Reset();
        rtv_heap_.Reset();
        presentation_window_ = nullptr;
        presentation_width_ = presentation_height_ = 0;
        texture_.Reset();
        upload_.Reset();
        fence_.Reset();
        command_list_.Reset();
        allocator_.Reset();
        queue_.Reset();
        device_.Reset();
        width_ = height_ = 0;
        fence_value_ = 0;
        upload_size_ = 0;
        footprint_ = {};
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
        if (FAILED(command_list_->Close())) {
            synchronization_guard_.latch_failure();
            return false;
        }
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
        texture_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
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

    // Creates the DXGI flip-model swap chain for the viewport child HWND.
    // The frame upload is copied into the current back buffer before Present.
    [[nodiscard]] bool initialize_for_window(HWND window,
                                             std::uint32_t width,
                                             std::uint32_t height) {
        if (window == nullptr || !IsWindow(window) || !initialize(width, height))
            return false;

        Microsoft::WRL::ComPtr<IDXGIFactory4> factory;
        if (FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory))))
            return false;

        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = static_cast<UINT>(back_buffers_.size());
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;

        Microsoft::WRL::ComPtr<IDXGISwapChain1> swap_chain;
        if (FAILED(factory->CreateSwapChainForHwnd(
                queue_.Get(), window, &desc, nullptr, nullptr, &swap_chain)) ||
            FAILED(swap_chain.As(&swap_chain_))) {
            swap_chain_.Reset();
            return false;
        }
        (void)factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);

        D3D12_DESCRIPTOR_HEAP_DESC heap_desc{};
        heap_desc.NumDescriptors = static_cast<UINT>(back_buffers_.size());
        heap_desc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        if (FAILED(device_->CreateDescriptorHeap(&heap_desc,
                                                  IID_PPV_ARGS(&rtv_heap_))) ||
            !create_back_buffer_views()) {
            release_swap_chain_resources();
            return false;
        }
        presentation_window_ = window;
        presentation_width_ = width;
        presentation_height_ = height;
        return true;
    }

    [[nodiscard]] bool has_window_presentation() const noexcept {
        return swap_chain_.Get() != nullptr && rtv_heap_.Get() != nullptr &&
               presentation_window_ != nullptr;
    }

    [[nodiscard]] bool resize_for_window(HWND window,
                                         std::uint32_t width,
                                         std::uint32_t height) {
        if (window == nullptr || !IsWindow(window) ||
            window != presentation_window_ || !swap_chain_ ||
            width == 0 || height == 0 || width > 1920 || height > 1080 ||
            synchronization_guard_.failed())
            return false;
        if (!synchronization_guard_.observe_wait(wait_for_gpu())) {
            // The queue may still reference the current swap-chain buffers.
            // Preserve them and prevent later resize/present attempts.
            synchronization_guard_.latch_failure();
            return false;
        }
        if (width == presentation_width_ && height == presentation_height_)
            return width == width_ && height == height_;

        // Build the new upload resources first. This keeps the active frame
        // resources intact if allocation fails before DXGI is resized.
        Microsoft::WRL::ComPtr<ID3D12Resource> next_texture;
        Microsoft::WRL::ComPtr<ID3D12Resource> next_upload;
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT next_footprint{};
        UINT64 next_upload_size = 0;
        if (!create_frame_resources(width, height, next_texture, next_upload,
                                    next_footprint, next_upload_size))
            return false;

        for (auto& buffer : back_buffers_) buffer.Reset();
        const HRESULT resized = swap_chain_->ResizeBuffers(
            static_cast<UINT>(back_buffers_.size()), width, height,
            DXGI_FORMAT_B8G8R8A8_UNORM, 0);
        if (FAILED(resized)) {
            // ResizeBuffers failure leaves the old swap chain dimensions in
            // place. Reacquire its buffers so the previous renderer remains usable.
            if (!create_back_buffer_views()) {
                synchronization_guard_.latch_failure();
                release_swap_chain_resources();
            }
            return false;
        }
        if (!create_back_buffer_views()) {
            // DXGI has changed dimensions but its new buffers could not be
            // attached. Fail closed rather than expose mismatched resources.
            synchronization_guard_.latch_failure();
            release_swap_chain_resources();
            return false;
        }

        texture_ = std::move(next_texture);
        upload_ = std::move(next_upload);
        footprint_ = next_footprint;
        upload_size_ = next_upload_size;
        width_ = width;
        height_ = height;
        presentation_width_ = width;
        presentation_height_ = height;
        return true;
    }

    [[nodiscard]] bool present(RendererFrameView frame) override {
        if (synchronization_guard_.failed() || !device_ || !queue_ ||
            !command_list_ || !allocator_ || !texture_ || !upload_ ||
            frame.width != width_ || frame.height != height_ ||
            frame.pixels_argb32.size() != static_cast<std::size_t>(width_) * height_ ||
            (swap_chain_ && (frame.width != presentation_width_ ||
                             frame.height != presentation_height_)))
            return false;
        if (!synchronization_guard_.observe_wait(wait_for_gpu())) {
            synchronization_guard_.latch_failure();
            return false;
        }

        void* mapped = nullptr;
        const D3D12_RANGE read_range{0, 0};
        if (FAILED(upload_->Map(0, &read_range, &mapped)) || !mapped)
            return false;
        auto* destination = static_cast<std::uint8_t*>(mapped);
        const auto* source = reinterpret_cast<const std::uint8_t*>(
            frame.pixels_argb32.data());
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
            FAILED(command_list_->Reset(allocator_.Get(), nullptr))) {
            // The command recording state can no longer be trusted. Stop
            // reusing this allocator/list rather than retrying with uncertain
            // D3D12 state after a device or driver failure.
            synchronization_guard_.latch_failure();
            return false;
        }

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
            const UINT back_buffer_index = swap_chain_->GetCurrentBackBufferIndex();
            if (back_buffer_index >= back_buffers_.size() ||
                !back_buffers_[back_buffer_index]) {
                synchronization_guard_.latch_failure();
                return false;
            }

            D3D12_RESOURCE_BARRIER barriers[2]{};
            barriers[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barriers[0].Transition.pResource = texture_.Get();
            barriers[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barriers[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            barriers[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            barriers[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            barriers[1].Transition.pResource = back_buffers_[back_buffer_index].Get();
            barriers[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            barriers[1].Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
            barriers[1].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            command_list_->ResourceBarrier(2, barriers);
            command_list_->CopyResource(back_buffers_[back_buffer_index].Get(),
                                        texture_.Get());

            D3D12_RESOURCE_BARRIER restore[2]{};
            restore[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            restore[0].Transition.pResource = back_buffers_[back_buffer_index].Get();
            restore[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            restore[0].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
            restore[0].Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
            restore[1].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            restore[1].Transition.pResource = texture_.Get();
            restore[1].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            restore[1].Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
            restore[1].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            command_list_->ResourceBarrier(2, restore);
        }

        if (FAILED(command_list_->Close())) {
            // Command recording did not produce a submit-ready list. Do not
            // attempt to reuse this allocator/list after an uncertain driver
            // failure; reset will preserve resources if GPU completion is unknown.
            synchronization_guard_.latch_failure();
            return false;
        }
        ID3D12CommandList* lists[] = {command_list_.Get()};
        queue_->ExecuteCommandLists(1, lists);

        if (swap_chain_) {
            const HRESULT presented = swap_chain_->Present(1, 0);
            // The command list has already been submitted; always fence it even
            // when DXGI reports an occluded window or a presentation failure.
            if (!signal_and_wait()) return false;
            if (presented == DXGI_STATUS_OCCLUDED) return true;
            if (FAILED(presented)) return false;
        } else if (!signal_and_wait()) {
            return false;
        }
        ++present_count_;
        return true;
    }

    [[nodiscard]] std::uint64_t present_count() const noexcept {
        return present_count_;
    }

private:
    void abandon_unreleasable_resources() noexcept {
        (void)swap_chain_.Detach();
        (void)rtv_heap_.Detach();
        for (auto& buffer : back_buffers_) (void)buffer.Detach();
        (void)device_.Detach();
        (void)queue_.Detach();
        (void)allocator_.Detach();
        (void)command_list_.Detach();
        (void)fence_.Detach();
        (void)texture_.Detach();
        (void)upload_.Detach();
        // Keep the event handle alive too: a failed wait may still have an
        // outstanding SetEventOnCompletion registration.
        fence_event_ = nullptr;
    }

    void release_swap_chain_resources() noexcept {
        for (auto& buffer : back_buffers_) buffer.Reset();
        swap_chain_.Reset();
        rtv_heap_.Reset();
        presentation_window_ = nullptr;
        presentation_width_ = presentation_height_ = 0;
    }

    [[nodiscard]] bool create_back_buffer_views() {
        if (!device_ || !swap_chain_ || !rtv_heap_) return false;
        auto handle = rtv_heap_->GetCPUDescriptorHandleForHeapStart();
        const UINT stride =
            device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        for (UINT i = 0; i < static_cast<UINT>(back_buffers_.size()); ++i) {
            if (FAILED(swap_chain_->GetBuffer(i, IID_PPV_ARGS(&back_buffers_[i]))))
                return false;
            device_->CreateRenderTargetView(back_buffers_[i].Get(), nullptr, handle);
            handle.ptr += stride;
        }
        return true;
    }

    [[nodiscard]] bool create_frame_resources(
        std::uint32_t width, std::uint32_t height,
        Microsoft::WRL::ComPtr<ID3D12Resource>& texture,
        Microsoft::WRL::ComPtr<ID3D12Resource>& upload,
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT& footprint,
        UINT64& upload_size) {
        if (!device_ || width == 0 || height == 0) return false;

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
        texture_desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        texture_desc.SampleDesc.Count = 1;
        texture_desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        if (FAILED(device_->CreateCommittedResource(
                &default_heap, D3D12_HEAP_FLAG_NONE, &texture_desc,
                D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                IID_PPV_ARGS(&texture))))
            return false;

        UINT rows = 0;
        UINT64 row_size = 0;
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
                IID_PPV_ARGS(&upload))))
            return false;
        return true;
    }

    [[nodiscard]] bool wait_for_gpu() noexcept {
        // No fence value means this renderer has not submitted GPU work yet;
        // an empty synchronization setup is therefore safe during first init
        // and reset. Once work is pending, every synchronization resource is
        // mandatory or queue completion cannot be proven.
        if (!synchronization_guard_.observe_wait_state(
                fence_value_ != 0, queue_.Get() != nullptr,
                fence_.Get() != nullptr, fence_event_ != nullptr))
            return false;
        if (fence_value_ == 0) return true;
        const auto initial_state = classify_fence_completion(
            fence_->GetCompletedValue(), fence_value_);
        // A removed device is not equivalent to a completed fence. In
        // particular, never reset the allocator/list based on UINT64_MAX.
        if (initial_state == D3D12FenceWaitState::DeviceRemoved) return false;
        if (initial_state == D3D12FenceWaitState::Complete) return true;

        const HRESULT registration_result =
            fence_->SetEventOnCompletion(fence_value_, fence_event_);
        const DWORD wait_result = SUCCEEDED(registration_result)
            ? WaitForSingleObject(fence_event_, INFINITE)
            : WAIT_FAILED;
        const auto final_state = classify_fence_wait_result(
            SUCCEEDED(registration_result), wait_result == WAIT_OBJECT_0,
            fence_->GetCompletedValue(), fence_value_);
        return final_state == D3D12FenceWaitState::Complete;
    }

    [[nodiscard]] bool signal_and_wait() noexcept {
        // This is called after ExecuteCommandLists. Missing synchronization
        // objects mean submitted work cannot be tracked to completion; fail
        // closed before dereferencing any COM pointer or reusing the list.
        if (!synchronization_guard_.observe_submission_resources(
                queue_.Get() != nullptr, fence_.Get() != nullptr,
                fence_event_ != nullptr))
            return false;

        // Even the practically
        // unreachable fence-counter exhaustion case must latch failure: the
        // submitted work has no new completion value to wait for, so the
        // allocator/list must never be reused.
        if (fence_value_ == UINT64_MAX) {
            synchronization_guard_.latch_failure();
            return false;
        }
        const UINT64 next_value = fence_value_ + 1;
        // Commit the tracked value only after Signal succeeds. Otherwise a
        // later wait could block forever on a fence value never submitted.
        const HRESULT signal_result = queue_->Signal(fence_.Get(), next_value);
        if (!synchronization_guard_.observe_signal(SUCCEEDED(signal_result))) {
            // ExecuteCommandLists has already submitted work. If Signal fails,
            // there is no reliable fence value with which to prove completion;
            // permanently stop reusing this allocator/list until destruction.
            return false;
        }
        fence_value_ = next_value;
        if (!synchronization_guard_.observe_wait(wait_for_gpu())) {
            synchronization_guard_.latch_failure();
            return false;
        }
        return true;
    }

    Microsoft::WRL::ComPtr<IDXGISwapChain3> swap_chain_{};
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> rtv_heap_{};
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, 2> back_buffers_{};
    HWND presentation_window_{};
    std::uint32_t presentation_width_{};
    std::uint32_t presentation_height_{};
    Microsoft::WRL::ComPtr<ID3D12Device> device_{};
    Microsoft::WRL::ComPtr<ID3D12CommandQueue> queue_{};
    Microsoft::WRL::ComPtr<ID3D12CommandAllocator> allocator_{};
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList> command_list_{};
    Microsoft::WRL::ComPtr<ID3D12Fence> fence_{};
    Microsoft::WRL::ComPtr<ID3D12Resource> texture_{};
    Microsoft::WRL::ComPtr<ID3D12Resource> upload_{};
    HANDLE fence_event_{};
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint_{};
    UINT64 upload_size_{};
    UINT64 fence_value_{};
    D3D12SynchronizationGuard synchronization_guard_{};
    std::uint32_t width_{};
    std::uint32_t height_{};
    std::uint64_t present_count_{};
};

} // namespace onix360::gpu
#endif

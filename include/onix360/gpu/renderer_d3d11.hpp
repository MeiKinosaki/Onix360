#pragma once
#include "onix360/gpu/renderer_interface.hpp"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <wrl/client.h>

namespace onix360::gpu {

// D3D11 frame upload backend. initialize_for_window enables native DXGI
// presentation; initialize alone remains an off-screen upload path.
class Direct3D11RendererBackend final : public IRendererBackend {
public:
    [[nodiscard]] RendererBackend backend() const noexcept override {
        return RendererBackend::Direct3D11;
    }

    [[nodiscard]] bool initialize(std::uint32_t width,
                                  std::uint32_t height) override {
        if (width == 0 || height == 0 || width > 1920 || height > 1080)
            return false;
        swap_chain_.Reset();
        swap_chain_buffer_.Reset();
        presentation_window_ = nullptr;
        device_.Reset();
        context_.Reset();
        texture_.Reset();
        width_ = height_ = 0;
        present_count_ = 0;
        UINT flags = 0;
#if defined(_DEBUG)
        flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
        D3D_FEATURE_LEVEL obtained{};
        const auto create_device = [&](D3D_DRIVER_TYPE driver, UINT creation_flags) {
            return D3D11CreateDevice(
                nullptr, driver, nullptr, creation_flags, nullptr, 0,
                D3D11_SDK_VERSION, &device_, &obtained, &context_);
        };
        HRESULT hr = create_device(D3D_DRIVER_TYPE_HARDWARE, flags);
#if defined(_DEBUG)
        // Developer machines and CI images do not always have the optional
        // Direct3D debug layer installed. Retry without it before falling back
        // to WARP so a debug build can still initialize the real renderer.
        if (FAILED(hr) && (flags & D3D11_CREATE_DEVICE_DEBUG) != 0) {
            context_.Reset();
            device_.Reset();
            flags &= ~D3D11_CREATE_DEVICE_DEBUG;
            hr = create_device(D3D_DRIVER_TYPE_HARDWARE, flags);
        }
#endif
        if (FAILED(hr)) {
            context_.Reset();
            device_.Reset();
            hr = create_device(D3D_DRIVER_TYPE_WARP, flags);
#if defined(_DEBUG)
            if (FAILED(hr) && (flags & D3D11_CREATE_DEVICE_DEBUG) != 0) {
                context_.Reset();
                device_.Reset();
                flags &= ~D3D11_CREATE_DEVICE_DEBUG;
                hr = create_device(D3D_DRIVER_TYPE_WARP, flags);
            }
#endif
            if (FAILED(hr)) return false;
        }
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &texture_))) {
            device_.Reset();
            context_.Reset();
            return false;
        }
        width_ = width;
        height_ = height;
        return true;
    }

    // Creates a windowed swap chain for the supplied Win32 host window.
    // The caller must keep the HWND alive until this backend is reinitialized
    // or destroyed. The off-screen initialize path remains available as fallback.
    [[nodiscard]] bool initialize_for_window(HWND window,
                                             std::uint32_t width,
                                             std::uint32_t height) {
        if (window == nullptr || !IsWindow(window) || !initialize(width, height))
            return false;

        Microsoft::WRL::ComPtr<IDXGIDevice> dxgi_device;
        Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
        Microsoft::WRL::ComPtr<IDXGIFactory> factory;
        if (FAILED(device_.As(&dxgi_device)) ||
            FAILED(dxgi_device->GetAdapter(&adapter)) ||
            FAILED(adapter->GetParent(IID_PPV_ARGS(&factory)))) {
            reset_swap_chain();
            return false;
        }

        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Width = width;
        desc.BufferDesc.Height = height;
        desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.OutputWindow = window;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        if (FAILED(factory->CreateSwapChain(device_.Get(), &desc, &swap_chain_)) ||
            FAILED(swap_chain_->GetBuffer(0, IID_PPV_ARGS(&swap_chain_buffer_)))) {
            reset_swap_chain();
            return false;
        }
        presentation_window_ = window;
        return true;
    }

    // Resize only the window presentation resources. Keep the D3D11 device
    // and immediate context alive; recreating them for every guest resolution
    // change is expensive and can invalidate unrelated device-side state.
    [[nodiscard]] bool resize_for_window(HWND window,
                                         std::uint32_t width,
                                         std::uint32_t height) {
        if (window == nullptr || !IsWindow(window) ||
            width == 0 || height == 0 || width > 1920 || height > 1080 ||
            !device_ || !context_ || !swap_chain_ ||
            window != presentation_window_)
            return false;
        if (width == width_ && height == height_ && swap_chain_buffer_ && texture_)
            return true;

        // DXGI ResizeBuffers requires every reference to the old backbuffer
        // to be released before resizing the swap chain.
        // The immediate context is private to this backend. Unbind any views
        // and flush deferred references before asking DXGI to release buffers.
        context_->ClearState();
        context_->Flush();
        swap_chain_buffer_.Reset();
        texture_.Reset();
        const HRESULT resize_result = swap_chain_->ResizeBuffers(
            0, width, height, DXGI_FORMAT_UNKNOWN, 0);
        if (SUCCEEDED(resize_result) &&
            SUCCEEDED(swap_chain_->GetBuffer(0, IID_PPV_ARGS(&swap_chain_buffer_)))) {
            D3D11_TEXTURE2D_DESC desc{};
            desc.Width = width;
            desc.Height = height;
            desc.MipLevels = 1;
            desc.ArraySize = 1;
            desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
            if (SUCCEEDED(device_->CreateTexture2D(&desc, nullptr, &texture_))) {
                width_ = width;
                height_ = height;
                present_count_ = 0;
                return true;
            }
        }

        // If the existing swap chain cannot be resized/rebuilt, fall back to
        // full initialization on the same HWND. This preserves the prior
        // recovery behavior while keeping the common resize path lightweight.
        reset_swap_chain();
        texture_.Reset();
        width_ = height_ = 0;
        return initialize_for_window(window, width, height);
    }

    [[nodiscard]] bool present(RendererFrameView frame) override {
        if (!device_ || !context_ || !texture_ ||
            frame.width != width_ || frame.height != height_ ||
            frame.pixels_argb32.size() != static_cast<std::size_t>(width_) * height_)
            return false;
        context_->UpdateSubresource(texture_.Get(), 0, nullptr,
            frame.pixels_argb32.data(), width_ * sizeof(std::uint32_t), 0);
        if (swap_chain_) {
            if (!swap_chain_buffer_) return false;
            context_->CopyResource(swap_chain_buffer_.Get(), texture_.Get());
            HRESULT present_result = swap_chain_->Present(1, 0);
            // Occluded is a successful DXGI status, but this frame was not
            // displayed. Keep the renderer alive and leave present_count_
            // unchanged so the counter reflects frames actually presented.
            if (present_result == DXGI_STATUS_OCCLUDED)
                return true;
            if (present_result == DXGI_ERROR_DEVICE_REMOVED ||
                present_result == DXGI_ERROR_DEVICE_RESET) {
                // A removed/reset adapter invalidates the device and all
                // resources. Recreate once on the same still-live HWND, then
                // retry this frame; never spin indefinitely on device loss.
                const HWND window = presentation_window_;
                const std::uint32_t frame_width = width_;
                const std::uint32_t frame_height = height_;
                if (window == nullptr || !IsWindow(window) ||
                    !initialize_for_window(window, frame_width, frame_height))
                    return false;

                context_->UpdateSubresource(texture_.Get(), 0, nullptr,
                    frame.pixels_argb32.data(),
                    frame_width * sizeof(std::uint32_t), 0);
                context_->CopyResource(swap_chain_buffer_.Get(), texture_.Get());
                present_result = swap_chain_->Present(1, 0);
                // The retry can also be occluded; preserve the same
                // non-fatal behavior and do not count an undisplayed frame.
                if (present_result == DXGI_STATUS_OCCLUDED)
                    return true;
            }
            if (FAILED(present_result)) return false;
        }
        ++present_count_;
        return true;
    }

    [[nodiscard]] bool has_window_presentation() const noexcept {
        return swap_chain_ != nullptr && swap_chain_buffer_ != nullptr;
    }

    [[nodiscard]] std::uint64_t present_count() const noexcept {
        return present_count_;
    }

private:
    void reset_swap_chain() noexcept {
        swap_chain_buffer_.Reset();
        swap_chain_.Reset();
        presentation_window_ = nullptr;
    }

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture_;
    Microsoft::WRL::ComPtr<IDXGISwapChain> swap_chain_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> swap_chain_buffer_;
    std::uint32_t width_{};
    std::uint32_t height_{};
    std::uint64_t present_count_{};
    HWND presentation_window_{};
};
} // namespace onix360::gpu
#endif

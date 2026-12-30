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

// D3D11 upload backend. It supports both an off-screen texture (for diagnostics)
// and a real DXGI swap chain bound to a Win32 window.
class Direct3D11RendererBackend final : public IRendererBackend {
public:
    [[nodiscard]] RendererBackend backend() const noexcept override {
        return RendererBackend::Direct3D11;
    }

    [[nodiscard]] bool initialize(std::uint32_t width,
                                  std::uint32_t height) override {
        if (!valid_dimensions(width, height)) return false;
        reset();
        UINT flags = creation_flags();
        D3D_FEATURE_LEVEL obtained{};
        HRESULT hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0,
            D3D11_SDK_VERSION, &device_, &obtained, &context_);
        if (FAILED(hr)) {
            reset();
            hr = D3D11CreateDevice(
                nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0,
                D3D11_SDK_VERSION, &device_, &obtained, &context_);
            if (FAILED(hr)) { reset(); return false; }
        }

        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width;
        desc.Height = height;
        desc.MipLevels = 1;
        desc.ArraySize = 1;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
        if (FAILED(device_->CreateTexture2D(&desc, nullptr, &texture_))) {
            reset();
            return false;
        }
        width_ = width;
        height_ = height;
        present_count_ = 0;
        return true;
    }

    // Creates a real windowed DXGI swap chain. The HWND must remain valid until
    // shutdown or until this backend is initialized again.
    [[nodiscard]] bool initialize_for_window(HWND window,
                                             std::uint32_t width,
                                             std::uint32_t height) {
        if (!window || !IsWindow(window) || !valid_dimensions(width, height))
            return false;
        reset();

        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Width = width;
        desc.BufferDesc.Height = height;
        desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.OutputWindow = window;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

        D3D_FEATURE_LEVEL obtained{};
        UINT flags = creation_flags();
        HRESULT hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0,
            D3D11_SDK_VERSION, &desc, &swap_chain_, &device_, &obtained, &context_);
        if (FAILED(hr)) {
            reset();
            hr = D3D11CreateDeviceAndSwapChain(
                nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0,
                D3D11_SDK_VERSION, &desc, &swap_chain_, &device_, &obtained, &context_);
            if (FAILED(hr)) { reset(); return false; }
        }
        if (!acquire_back_buffer()) { reset(); return false; }
        width_ = width;
        height_ = height;
        present_count_ = 0;
        return true;
    }

    [[nodiscard]] bool resize(std::uint32_t width, std::uint32_t height) {
        if (!swap_chain_ || !valid_dimensions(width, height)) return false;
        if (width == width_ && height == height_) return true;
        context_->OMSetRenderTargets(0, nullptr, nullptr);
        back_buffer_.Reset();
        const HRESULT hr = swap_chain_->ResizeBuffers(
            0, width, height, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) {
            // ResizeBuffers leaves the old buffers in place on failure.
            // Reacquire the previous back buffer so the renderer remains usable.
            (void)acquire_back_buffer();
            return false;
        }
        if (!acquire_back_buffer()) return false;
        width_ = width;
        height_ = height;
        return true;
    }

    [[nodiscard]] bool present(RendererFrameView frame) override {
        if (!device_ || !context_ ||
            frame.width != width_ || frame.height != height_ ||
            frame.rgba8.size() != static_cast<std::size_t>(width_) * height_)
            return false;

        if (swap_chain_) {
            if (!back_buffer_) return false;
            context_->UpdateSubresource(back_buffer_.Get(), 0, nullptr,
                frame.rgba8.data(), width_ * sizeof(std::uint32_t), 0);
            const HRESULT hr = swap_chain_->Present(0, 0);
            if (FAILED(hr)) return false;
        } else {
            if (!texture_) return false;
            context_->UpdateSubresource(texture_.Get(), 0, nullptr,
                frame.rgba8.data(), width_ * sizeof(std::uint32_t), 0);
        }
        ++present_count_;
        return true;
    }

    [[nodiscard]] bool has_swap_chain() const noexcept {
        return swap_chain_ != nullptr;
    }

    [[nodiscard]] std::uint64_t present_count() const noexcept {
        return present_count_;
    }

private:
    [[nodiscard]] static bool valid_dimensions(std::uint32_t width,
                                               std::uint32_t height) noexcept {
        return width != 0 && height != 0 && width <= 1920 && height <= 1080;
    }

    [[nodiscard]] static UINT creation_flags() noexcept {
        UINT flags = 0;
#if defined(_DEBUG)
        flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
        return flags;
    }

    [[nodiscard]] bool acquire_back_buffer() {
        return swap_chain_ &&
            SUCCEEDED(swap_chain_->GetBuffer(
                0, __uuidof(ID3D11Texture2D),
                reinterpret_cast<void**>(back_buffer_.GetAddressOf())));
    }

    void reset() noexcept {
        back_buffer_.Reset();
        swap_chain_.Reset();
        texture_.Reset();
        context_.Reset();
        device_.Reset();
        width_ = height_ = 0;
        present_count_ = 0;
    }

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture_;
    Microsoft::WRL::ComPtr<IDXGISwapChain> swap_chain_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> back_buffer_;
    std::uint32_t width_{};
    std::uint32_t height_{};
    std::uint64_t present_count_{};
};
} // namespace onix360::gpu
#endif

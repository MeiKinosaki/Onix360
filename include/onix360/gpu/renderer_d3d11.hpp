#pragma once
#include "onix360/gpu/renderer_interface.hpp"

#ifdef _WIN32
#include <windows.h>
#include <d3d11.h>
#include <dxgi.h>
#include <iterator>
#include <wrl/client.h>

namespace onix360::gpu {

// D3D11 upload backend. It supports both an off-screen texture (for diagnostics)
// and a real HWND swapchain. This is a presentation path, not Xenos shader emulation.
class Direct3D11RendererBackend final : public IRendererBackend {
public:
    [[nodiscard]] RendererBackend backend() const noexcept override {
        return RendererBackend::Direct3D11;
    }

    [[nodiscard]] bool initialize(std::uint32_t width,
                                  std::uint32_t height) override {
        if (!valid_dimensions(width, height)) return false;
        reset();
        if (!create_device(nullptr, nullptr, 0)) return false;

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
        return true;
    }

    // Creates a windowed swapchain bound to a real Win32 client window.
    [[nodiscard]] bool initialize_for_window(HWND window,
                                             std::uint32_t width,
                                             std::uint32_t height) {
        if (!IsWindow(window) || !valid_dimensions(width, height)) return false;
        reset();

        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Width = width;
        desc.BufferDesc.Height = height;
        // XenosFramebuffer stores 0xAARRGGBB words, which are BGRA bytes on
        // little-endian Windows. Match the swapchain format to that byte order.
        desc.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.BufferDesc.RefreshRate.Numerator = 0;
        desc.BufferDesc.RefreshRate.Denominator = 1;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 1;
        desc.OutputWindow = window;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

        const D3D_FEATURE_LEVEL levels[] = {
            D3D_FEATURE_LEVEL_11_0,
            D3D_FEATURE_LEVEL_10_1,
            D3D_FEATURE_LEVEL_10_0
        };
        UINT flags = 0;
#if defined(_DEBUG)
        flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
        HRESULT hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags,
            levels, static_cast<UINT>(std::size(levels)),
            D3D11_SDK_VERSION, &desc, &swap_chain_, &device_,
            &feature_level_, &context_);
#if defined(_DEBUG)
        if (FAILED(hr)) {
            swap_chain_.Reset();
            device_.Reset();
            context_.Reset();
            hr = D3D11CreateDeviceAndSwapChain(
                nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
                levels, static_cast<UINT>(std::size(levels)),
                D3D11_SDK_VERSION, &desc, &swap_chain_, &device_,
                &feature_level_, &context_);
        }
#endif
        if (FAILED(hr)) {
            swap_chain_.Reset();
            device_.Reset();
            context_.Reset();
            hr = D3D11CreateDeviceAndSwapChain(
                nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
                levels, static_cast<UINT>(std::size(levels)),
                D3D11_SDK_VERSION, &desc, &swap_chain_, &device_,
                &feature_level_, &context_);
        }
        if (FAILED(hr)) {
            reset();
            return false;
        }
        width_ = width;
        height_ = height;
        present_count_ = 0;
        return true;
    }

    [[nodiscard]] bool present(RendererFrameView frame) override {
        if (!device_ || !context_ || !texture_ ||
            frame.width != width_ || frame.height != height_ ||
            frame.rgba8.size() != static_cast<std::size_t>(width_) * height_)
            return false;
        context_->UpdateSubresource(texture_.Get(), 0, nullptr,
            frame.rgba8.data(), width_ * sizeof(std::uint32_t), 0);
        ++present_count_;
        return true;
    }

    // Uploads a complete BGRA-compatible frame to the swapchain backbuffer and
    // presents it. DXGI stretches the swapchain image to the child/client area.
    [[nodiscard]] bool present_window(RendererFrameView frame, bool vsync) {
        if (!swap_chain_ || !device_ || !context_ ||
            !valid_dimensions(frame.width, frame.height) ||
            frame.rgba8.size() != static_cast<std::size_t>(frame.width) * frame.height)
            return false;

        if (frame.width != width_ || frame.height != height_) {
            const HRESULT resized = swap_chain_->ResizeBuffers(
                0, frame.width, frame.height, DXGI_FORMAT_UNKNOWN, 0);
            if (FAILED(resized)) return false;
            width_ = frame.width;
            height_ = frame.height;
        }

        Microsoft::WRL::ComPtr<ID3D11Texture2D> back_buffer;
        if (FAILED(swap_chain_->GetBuffer(
                0, __uuidof(ID3D11Texture2D),
                reinterpret_cast<void**>(back_buffer.GetAddressOf()))))
            return false;

        context_->UpdateSubresource(back_buffer.Get(), 0, nullptr,
            frame.rgba8.data(), frame.width * sizeof(std::uint32_t), 0);
        const HRESULT result = swap_chain_->Present(vsync ? 1U : 0U, 0);
        if (FAILED(result)) return false;
        ++present_count_;
        return true;
    }

    [[nodiscard]] std::uint64_t present_count() const noexcept {
        return present_count_;
    }

    [[nodiscard]] bool has_window_swapchain() const noexcept {
        return static_cast<bool>(swap_chain_);
    }

private:
    [[nodiscard]] static bool valid_dimensions(std::uint32_t width,
                                              std::uint32_t height) noexcept {
        return width != 0 && height != 0 && width <= 1920 && height <= 1080;
    }

    [[nodiscard]] bool create_device(HWND, IDXGISwapChain*, UINT) {
        UINT flags = 0;
#if defined(_DEBUG)
        flags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
        HRESULT hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0,
            D3D11_SDK_VERSION, &device_, &feature_level_, &context_);
#if defined(_DEBUG)
        if (FAILED(hr)) {
            device_.Reset();
            context_.Reset();
            hr = D3D11CreateDevice(
                nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                D3D11_SDK_VERSION, &device_, &feature_level_, &context_);
        }
#endif
        if (FAILED(hr)) {
            device_.Reset();
            context_.Reset();
            hr = D3D11CreateDevice(
                nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0,
                D3D11_SDK_VERSION, &device_, &feature_level_, &context_);
        }
        return SUCCEEDED(hr);
    }

    void reset() noexcept {
        if (context_) context_->ClearState();
        texture_.Reset();
        swap_chain_.Reset();
        context_.Reset();
        device_.Reset();
        width_ = height_ = 0;
        present_count_ = 0;
    }

    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext> context_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture_;
    Microsoft::WRL::ComPtr<IDXGISwapChain> swap_chain_;
    D3D_FEATURE_LEVEL feature_level_{D3D_FEATURE_LEVEL_11_0};
    std::uint32_t width_{};
    std::uint32_t height_{};
    std::uint64_t present_count_{};
};
} // namespace onix360::gpu
#endif

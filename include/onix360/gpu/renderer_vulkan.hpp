#pragma once

#include "onix360/gpu/renderer_interface.hpp"

#if defined(ONIX360_HAS_VULKAN_BACKEND)
#if defined(_WIN32)
#ifndef VK_USE_PLATFORM_WIN32_KHR
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#include <windows.h>
#endif
#include <vulkan/vulkan.h>
#include <cstring>
#include <limits>
#include <vector>

namespace onix360::gpu {

// Vulkan 1.2 frame-upload backend with optional Win32 swapchain presentation.
// Xenos shader execution remains separate work.
class VulkanRendererBackend final : public IRendererBackend {
public:
    VulkanRendererBackend() = default;
    ~VulkanRendererBackend() override { cleanup(); }
    VulkanRendererBackend(const VulkanRendererBackend&) = delete;
    VulkanRendererBackend& operator=(const VulkanRendererBackend&) = delete;

    [[nodiscard]] RendererBackend backend() const noexcept override {
        return RendererBackend::Vulkan;
    }

#if defined(_WIN32)
    // Win32 WSI path creates a surface/swapchain and presents uploaded host frames.
    [[nodiscard]] bool initialize_for_window(HWND window, std::uint32_t width, std::uint32_t height) {
        if (!window) return false;
        window_ = window;
        if (!initialize(width, height)) { window_ = nullptr; return false; }
        return surface_ != VK_NULL_HANDLE;
    }
    [[nodiscard]] bool has_surface() const noexcept { return surface_ != VK_NULL_HANDLE; }

    // Explicitly refresh the presentation chain after a host-window resize.
    // The upload image, logical frame dimensions, and Vulkan device are retained.
    [[nodiscard]] bool refresh_swapchain() {
        if (!device_ || !surface_ || !swapchain_ || !window_ || !IsWindow(window_))
            return false;
        swapchain_recreate_pending_ = true;
        return recreate_swapchain();
    }

    // Rebuilds device-dependent resources and the WSI swapchain for a new
    // framebuffer size. The HWND remains caller-owned and is retained by cleanup().
    [[nodiscard]] bool resize(std::uint32_t width, std::uint32_t height) {
        if (!window_ || !IsWindow(window_) || width == 0 || height == 0 ||
            width > 1920 || height > 1080)
            return false;
        return initialize_for_window(window_, width, height);
    }
#endif

    [[nodiscard]] bool initialize(std::uint32_t width,
                                  std::uint32_t height) override {
        cleanup();
        if (width == 0 || height == 0 || width > 1920 || height > 1080)
            return false;
        width_ = width;
        height_ = height;
        const VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr,
            "Onix360", VK_MAKE_VERSION(1,0,0), "Onix360", VK_MAKE_VERSION(1,0,0),
            VK_API_VERSION_1_2};
#if defined(_WIN32)
        const char* instance_extensions[2]{};
        std::uint32_t instance_extension_count = 0;
        if (window_) {
            instance_extensions[instance_extension_count++] = VK_KHR_SURFACE_EXTENSION_NAME;
            instance_extensions[instance_extension_count++] = VK_KHR_WIN32_SURFACE_EXTENSION_NAME;
        }
        const VkInstanceCreateInfo instance_info{
            VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr,
            instance_extension_count, instance_extensions};
#else
        const VkInstanceCreateInfo instance_info{
            VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 0, nullptr};
#endif
        if (vkCreateInstance(&instance_info, nullptr, &instance_) != VK_SUCCESS) return fail();
#if defined(_WIN32)
        if (window_) {
            const VkWin32SurfaceCreateInfoKHR surface_info{
                VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR, nullptr, 0,
                GetModuleHandleW(nullptr), window_};
            if (vkCreateWin32SurfaceKHR(instance_, &surface_info, nullptr, &surface_) != VK_SUCCESS) return fail();
        }
#endif
        std::uint32_t count = 0;
        if (vkEnumeratePhysicalDevices(instance_, &count, nullptr) != VK_SUCCESS ||
            count == 0) return fail();
        std::vector<VkPhysicalDevice> devices(count);
        if (vkEnumeratePhysicalDevices(instance_, &count, devices.data()) != VK_SUCCESS)
            return fail();
        std::uint32_t best_device_score = 0;
        for (const auto candidate : devices) {
            VkPhysicalDeviceProperties properties{};
            vkGetPhysicalDeviceProperties(candidate, &properties);
            if (VK_VERSION_MAJOR(properties.apiVersion) < 1 ||
                (VK_VERSION_MAJOR(properties.apiVersion) == 1 &&
                 VK_VERSION_MINOR(properties.apiVersion) < 2) ||
                properties.limits.maxImageDimension2D < (std::max)(width_, height_))
                continue;

            // Validate the exact image configuration we create below. A format
            // feature bit alone does not guarantee that this extent/usage/sample
            // count is supported by the physical device.
            VkImageFormatProperties image_properties{};
            if (vkGetPhysicalDeviceImageFormatProperties(
                    candidate, VK_FORMAT_R8G8B8A8_UNORM, VK_IMAGE_TYPE_2D,
                    VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT,
                    0, &image_properties) != VK_SUCCESS ||
                width_ > image_properties.maxExtent.width ||
                height_ > image_properties.maxExtent.height ||
                (image_properties.sampleCounts & VK_SAMPLE_COUNT_1_BIT) == 0)
                continue;

            VkFormatProperties frame_format{};
            vkGetPhysicalDeviceFormatProperties(candidate,
                VK_FORMAT_R8G8B8A8_UNORM, &frame_format);
            constexpr VkFormatFeatureFlags required_frame_features =
                VK_FORMAT_FEATURE_TRANSFER_DST_BIT | VK_FORMAT_FEATURE_TRANSFER_SRC_BIT |
                VK_FORMAT_FEATURE_BLIT_SRC_BIT;
            if ((frame_format.optimalTilingFeatures & required_frame_features) !=
                required_frame_features)
                continue;
            std::uint32_t queue_count = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &queue_count, nullptr);
            std::vector<VkQueueFamilyProperties> queues(queue_count);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &queue_count, queues.data());
#if defined(_WIN32)
            if (surface_ && !supports_swapchain_extension(candidate)) continue;
#endif
            std::uint32_t graphics_family = queue_count;
            for (std::uint32_t i = 0; i < queue_count; ++i) {
                if (queues[i].queueCount == 0 || (queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) continue;
#if defined(_WIN32)
                if (surface_) {
                    VkBool32 can_present = VK_FALSE;
                    if (vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface_, &can_present) != VK_SUCCESS || can_present != VK_TRUE) continue;
                }
#endif
                graphics_family = i;
                break;
            }
            if (graphics_family == queue_count) continue;

            // Prefer discrete GPUs, then integrated GPUs, while retaining a
            // valid fallback for virtual/CPU Vulkan implementations.
            std::uint32_t score = 1;
            if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU)
                score = 300;
            else if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU)
                score = 200;
            else if (properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_VIRTUAL_GPU)
                score = 100;
            if (!physical_device_ || score > best_device_score) {
                physical_device_ = candidate;
                queue_family_ = graphics_family;
                best_device_score = score;
            }
        }
        if (!physical_device_) return fail();
        float priority = 1.0F;
        const VkDeviceQueueCreateInfo queue_info{
            VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0,
            queue_family_, 1, &priority};
#if defined(_WIN32)
        const char* device_extensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        const std::uint32_t device_extension_count = surface_ ? 1U : 0U;
        const char* const* enabled_device_extensions = surface_ ? device_extensions : nullptr;
#else
        constexpr std::uint32_t device_extension_count = 0;
        const char* const* enabled_device_extensions = nullptr;
#endif
        const VkDeviceCreateInfo device_info{
            VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &queue_info,
            0, nullptr, device_extension_count, enabled_device_extensions, nullptr};
        if (vkCreateDevice(physical_device_, &device_info, nullptr, &device_) != VK_SUCCESS)
            return fail();
        vkGetDeviceQueue(device_, queue_family_, 0, &queue_);
        if (!queue_) return fail();

        const VkCommandPoolCreateInfo pool_info{
            VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr,
            VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, queue_family_};
        if (vkCreateCommandPool(device_, &pool_info, nullptr, &command_pool_) != VK_SUCCESS)
            return fail();
        const VkCommandBufferAllocateInfo command_info{
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr,
            command_pool_, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
        if (vkAllocateCommandBuffers(device_, &command_info, &command_buffer_) != VK_SUCCESS)
            return fail();
        const VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr,
            VK_FENCE_CREATE_SIGNALED_BIT};
        if (vkCreateFence(device_, &fence_info, nullptr, &fence_) != VK_SUCCESS)
            return fail();

        const VkDeviceSize bytes = static_cast<VkDeviceSize>(width_) * height_ * 4U;
        const VkBufferCreateInfo buffer_info{
            VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO, nullptr, 0, bytes,
            VK_BUFFER_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE, 0, nullptr};
        if (vkCreateBuffer(device_, &buffer_info, nullptr, &staging_buffer_) != VK_SUCCESS)
            return fail();
        VkMemoryRequirements staging_requirements{};
        vkGetBufferMemoryRequirements(device_, staging_buffer_, &staging_requirements);
        std::uint32_t memory_type = 0;
        if (!find_memory_type(staging_requirements.memoryTypeBits,
                VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                memory_type)) return fail();
        const VkMemoryAllocateInfo staging_alloc{
            VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr,
            staging_requirements.size, memory_type};
        if (vkAllocateMemory(device_, &staging_alloc, nullptr, &staging_memory_) != VK_SUCCESS ||
            vkBindBufferMemory(device_, staging_buffer_, staging_memory_, 0) != VK_SUCCESS ||
            vkMapMemory(device_, staging_memory_, 0, bytes, 0, &mapped_) != VK_SUCCESS)
            return fail();

        const VkImageCreateInfo image_info{
            VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO, nullptr, 0, VK_IMAGE_TYPE_2D,
            VK_FORMAT_R8G8B8A8_UNORM, {width_, height_, 1}, 1, 1,
            VK_SAMPLE_COUNT_1_BIT, VK_IMAGE_TILING_OPTIMAL,
            VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT, VK_SHARING_MODE_EXCLUSIVE,
            0, nullptr, VK_IMAGE_LAYOUT_UNDEFINED};
        if (vkCreateImage(device_, &image_info, nullptr, &image_) != VK_SUCCESS)
            return fail();
        VkMemoryRequirements image_requirements{};
        vkGetImageMemoryRequirements(device_, image_, &image_requirements);
        if (!find_memory_type(image_requirements.memoryTypeBits,
                              VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, memory_type) &&
            !find_memory_type(image_requirements.memoryTypeBits, 0, memory_type))
            return fail();
        const VkMemoryAllocateInfo image_alloc{
            VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO, nullptr,
            image_requirements.size, memory_type};
        if (vkAllocateMemory(device_, &image_alloc, nullptr, &image_memory_) != VK_SUCCESS ||
            vkBindImageMemory(device_, image_, image_memory_, 0) != VK_SUCCESS)
            return fail();
#if defined(_WIN32)
        if (surface_ && !create_swapchain()) return fail();
#endif
        return true;
    }

    [[nodiscard]] bool present(RendererFrameView frame) override {
        if (!device_ || !mapped_ || frame.width != width_ || frame.height != height_ ||
            frame.rgba8.size() != static_cast<std::size_t>(width_) * height_)
            return false;
        std::memcpy(mapped_, frame.rgba8.data(), frame.rgba8.size_bytes());
        // Keep the fence signaled while recording. If command-buffer
        // recording fails, the next frame must not wait forever on a fence
        // that was reset but never submitted.
        if (vkWaitForFences(device_, 1, &fence_, VK_TRUE, UINT64_MAX) != VK_SUCCESS)
            return false;
#if defined(_WIN32)
        if (swapchain_recreate_pending_ && !recreate_swapchain())
            return false;
        std::uint32_t swapchain_image_index = 0;
        if (swapchain_) {
            const VkResult acquired = vkAcquireNextImageKHR(device_, swapchain_, UINT64_MAX,
                image_available_, VK_NULL_HANDLE, &swapchain_image_index);
            if (acquired == VK_ERROR_OUT_OF_DATE_KHR) {
                swapchain_recreate_pending_ = true;
                return false;
            }
            if (acquired == VK_SUBOPTIMAL_KHR)
                swapchain_recreate_pending_ = true;
            else if (acquired != VK_SUCCESS)
                return false;
        }
#endif
        if (vkResetCommandBuffer(command_buffer_, 0) != VK_SUCCESS) return false;
        const VkCommandBufferBeginInfo begin{
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
            VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
        if (vkBeginCommandBuffer(command_buffer_, &begin) != VK_SUCCESS) return false;
#if defined(_WIN32)
        const bool image_is_blit_source = swapchain_ != VK_NULL_HANDLE && image_initialized_;
#else
        constexpr bool image_is_blit_source = false;
#endif
        const VkImageMemoryBarrier barrier{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr,
            image_initialized_ ? (image_is_blit_source ? VK_ACCESS_TRANSFER_READ_BIT :
                                  VK_ACCESS_TRANSFER_WRITE_BIT) : 0,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            image_initialized_ ? (image_is_blit_source ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL :
                                  VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) : VK_IMAGE_LAYOUT_UNDEFINED,
            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
            VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image_,
            {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
        vkCmdPipelineBarrier(command_buffer_,
            image_initialized_ ? VK_PIPELINE_STAGE_TRANSFER_BIT : VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
            VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        const VkBufferImageCopy region{0, 0, 0,
            {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1}, {0,0,0}, {width_,height_,1}};
        vkCmdCopyBufferToImage(command_buffer_, staging_buffer_, image_,
                               VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
#if defined(_WIN32)
        if (swapchain_) {
            const VkImageMemoryBarrier source_for_blit{
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                VK_QUEUE_FAMILY_IGNORED, VK_QUEUE_FAMILY_IGNORED, image_,
                {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            vkCmdPipelineBarrier(command_buffer_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                &source_for_blit);
        }
        if (swapchain_) {
            const VkImage swap_image = swapchain_images_[swapchain_image_index];
            const VkImageMemoryBarrier to_transfer{
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr, 0,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_QUEUE_FAMILY_IGNORED,
                VK_QUEUE_FAMILY_IGNORED, swap_image,
                {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            vkCmdPipelineBarrier(command_buffer_, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_transfer);
            const VkImageBlit blit{
                {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                {{0, 0, 0}, {static_cast<std::int32_t>(width_),
                             static_cast<std::int32_t>(height_), 1}},
                {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1},
                {{0, 0, 0}, {static_cast<std::int32_t>(swapchain_extent_.width),
                             static_cast<std::int32_t>(swapchain_extent_.height), 1}}};
            vkCmdBlitImage(command_buffer_, image_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                swap_image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_NEAREST);
            const VkImageMemoryBarrier to_present{
                VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr,
                VK_ACCESS_TRANSFER_WRITE_BIT, 0, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_QUEUE_FAMILY_IGNORED,
                VK_QUEUE_FAMILY_IGNORED, swap_image,
                {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            vkCmdPipelineBarrier(command_buffer_, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &to_present);
        }
#endif
        if (vkEndCommandBuffer(command_buffer_) != VK_SUCCESS) return false;
#if defined(_WIN32)
        const VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSemaphore render_finished_for_frame = VK_NULL_HANDLE;
        if (swapchain_) {
            if (swapchain_image_index >= render_finished_.size()) return false;
            render_finished_for_frame = render_finished_[swapchain_image_index];
            if (render_finished_for_frame == VK_NULL_HANDLE) return false;
        }
        const VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr,
            swapchain_ ? 1U : 0U, swapchain_ ? &image_available_ : nullptr,
            swapchain_ ? &wait_stage : nullptr, 1, &command_buffer_,
            swapchain_ ? 1U : 0U, swapchain_ ? &render_finished_for_frame : nullptr};
#else
        const VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr,
            0, nullptr, nullptr, 1, &command_buffer_, 0, nullptr};
#endif
        if (vkResetFences(device_, 1, &fence_) != VK_SUCCESS) return false;
        if (vkQueueSubmit(queue_, 1, &submit, fence_) != VK_SUCCESS) {
            // Restore a signaled fence after a rejected submission so a later
            // present attempt cannot block on work that was never queued.
            vkDestroyFence(device_, fence_, nullptr);
            fence_ = VK_NULL_HANDLE;
            const VkFenceCreateInfo recovery_fence{
                VK_STRUCTURE_TYPE_FENCE_CREATE_INFO, nullptr,
                VK_FENCE_CREATE_SIGNALED_BIT};
            if (vkCreateFence(device_, &recovery_fence, nullptr, &fence_) != VK_SUCCESS)
                return false;
            return false;
        }
        if (vkWaitForFences(device_, 1, &fence_, VK_TRUE, UINT64_MAX) != VK_SUCCESS)
            return false;
#if defined(_WIN32)
        if (swapchain_) {
            if (swapchain_image_index >= render_finished_.size()) return false;
            const VkSemaphore present_ready = render_finished_[swapchain_image_index];
            const VkPresentInfoKHR present_info{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR,
                nullptr, 1, &present_ready, 1, &swapchain_, &swapchain_image_index,
                nullptr};
            const VkResult presented = vkQueuePresentKHR(queue_, &present_info);
            // A render-finished semaphore is owned by its swapchain image and
            // is reused only after that image is acquired again. The submit
            // fence above protects reuse of image_available_; no queue-wide
            // idle is needed on the normal presentation path.
            if (presented == VK_ERROR_OUT_OF_DATE_KHR ||
                presented == VK_SUBOPTIMAL_KHR) {
                swapchain_recreate_pending_ = true;
                return false;
            }
            if (presented != VK_SUCCESS) return false;
        }
#endif
        image_initialized_ = true;
        ++present_count_;
        return true;
    }

    [[nodiscard]] std::uint64_t present_count() const noexcept { return present_count_; }

private:
#if defined(_WIN32)
    [[nodiscard]] bool recreate_swapchain() {
        if (!device_ || !surface_ || !window_ || !IsWindow(window_))
            return false;
        // Recreation is an exceptional path, so wait for outstanding graphics
        // and presentation work before destroying image-owned semaphores.
        if (vkDeviceWaitIdle(device_) != VK_SUCCESS)
            return false;
        destroy_swapchain();
        if (!create_swapchain())
            return false;
        swapchain_recreate_pending_ = false;
        return true;
    }

    [[nodiscard]] bool create_swapchain() {
        VkSurfaceCapabilitiesKHR capabilities{};
        if (vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
                physical_device_, surface_, &capabilities) != VK_SUCCESS ||
            (capabilities.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) == 0)
            return false;
        std::uint32_t format_count = 0;
        if (vkGetPhysicalDeviceSurfaceFormatsKHR(
                physical_device_, surface_, &format_count, nullptr) != VK_SUCCESS ||
            format_count == 0) return false;
        std::vector<VkSurfaceFormatKHR> formats(format_count);
        if (vkGetPhysicalDeviceSurfaceFormatsKHR(
                physical_device_, surface_, &format_count, formats.data()) != VK_SUCCESS)
            return false;
        VkSurfaceFormatKHR chosen{};
        bool found = false;
        // Prefer exact RGBA presentation, but allow the common BGRA swapchain
        // format too: vkCmdBlitImage performs the channel-format conversion.
        constexpr VkFormat preferred_formats[] = {
            VK_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM};
        for (const auto preferred : preferred_formats) {
            for (const auto& format : formats) {
                if (format.format == preferred &&
                    format.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                    VkFormatProperties properties{};
                    vkGetPhysicalDeviceFormatProperties(
                        physical_device_, format.format, &properties);
                    if ((properties.optimalTilingFeatures &
                         VK_FORMAT_FEATURE_BLIT_DST_BIT) == 0)
                        continue;
                    chosen = format;
                    found = true;
                    break;
                }
            }
            if (found) break;
        }
        if (!found) return false;
        swapchain_format_ = chosen.format;
        if ((capabilities.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) != 0)
            surface_transform_ = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        else surface_transform_ = capabilities.currentTransform;
        VkCompositeAlphaFlagBitsKHR composite = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        if ((capabilities.supportedCompositeAlpha & composite) == 0) {
            const VkCompositeAlphaFlagBitsKHR choices[] = {
                VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR,
                VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR};
            bool selected = false;
            for (const auto candidate : choices)
                if ((capabilities.supportedCompositeAlpha & candidate) != 0) {
                    composite = candidate; selected = true; break;
                }
            if (!selected) return false;
        }
        swapchain_extent_ = capabilities.currentExtent;
        if (swapchain_extent_.width == UINT32_MAX) {
            swapchain_extent_.width = (std::max)(capabilities.minImageExtent.width,
                (std::min)(width_, capabilities.maxImageExtent.width));
            swapchain_extent_.height = (std::max)(capabilities.minImageExtent.height,
                (std::min)(height_, capabilities.maxImageExtent.height));
        }
        if (swapchain_extent_.width == 0 || swapchain_extent_.height == 0) return false;
        std::uint32_t image_count = capabilities.minImageCount + 1;
        if (capabilities.maxImageCount && image_count > capabilities.maxImageCount)
            image_count = capabilities.maxImageCount;
        const VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR,
            nullptr, 0, surface_, image_count, chosen.format, chosen.colorSpace,
            swapchain_extent_, 1, VK_IMAGE_USAGE_TRANSFER_DST_BIT,
            VK_SHARING_MODE_EXCLUSIVE, 0, nullptr, surface_transform_, composite,
            VK_PRESENT_MODE_FIFO_KHR, VK_TRUE, VK_NULL_HANDLE};
        if (vkCreateSwapchainKHR(device_, &info, nullptr, &swapchain_) != VK_SUCCESS)
            return false;
        std::uint32_t actual_count = 0;
        if (vkGetSwapchainImagesKHR(device_, swapchain_, &actual_count, nullptr) != VK_SUCCESS ||
            actual_count == 0) return false;
        swapchain_images_.resize(actual_count);
        if (vkGetSwapchainImagesKHR(device_, swapchain_, &actual_count,
                                    swapchain_images_.data()) != VK_SUCCESS) return false;
        const VkSemaphoreCreateInfo semaphore_info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO,
            nullptr, 0};
        if (vkCreateSemaphore(device_, &semaphore_info, nullptr, &image_available_) != VK_SUCCESS)
            return false;
        render_finished_.resize(actual_count, VK_NULL_HANDLE);
        for (auto& semaphore : render_finished_) {
            if (vkCreateSemaphore(device_, &semaphore_info, nullptr, &semaphore) != VK_SUCCESS)
                return false;
        }
        return true;
    }

    void destroy_swapchain() noexcept {
        if (device_ && image_available_) vkDestroySemaphore(device_, image_available_, nullptr);
        for (const auto semaphore : render_finished_)
            if (device_ && semaphore) vkDestroySemaphore(device_, semaphore, nullptr);
        image_available_ = VK_NULL_HANDLE;
        render_finished_.clear();
        if (device_ && swapchain_) vkDestroySwapchainKHR(device_, swapchain_, nullptr);
        swapchain_ = VK_NULL_HANDLE;
        swapchain_images_.clear();
        swapchain_extent_ = {};
        swapchain_format_ = VK_FORMAT_UNDEFINED;
    }

    [[nodiscard]] bool supports_swapchain_extension(VkPhysicalDevice device) const {
        std::uint32_t count = 0;
        if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, nullptr) != VK_SUCCESS) return false;
        std::vector<VkExtensionProperties> extensions(count);
        if (vkEnumerateDeviceExtensionProperties(device, nullptr, &count, extensions.data()) != VK_SUCCESS) return false;
        for (const auto& extension : extensions)
            if (std::strcmp(extension.extensionName, VK_KHR_SWAPCHAIN_EXTENSION_NAME) == 0) return true;
        return false;
    }
#endif
    [[nodiscard]] bool find_memory_type(std::uint32_t bits, VkMemoryPropertyFlags flags,
                                        std::uint32_t& result) const {
        VkPhysicalDeviceMemoryProperties properties{};
        vkGetPhysicalDeviceMemoryProperties(physical_device_, &properties);
        for (std::uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
            if ((bits & (1U << i)) &&
                (properties.memoryTypes[i].propertyFlags & flags) == flags) {
                result = i;
                return true;
            }
        }
        return false;
    }
    [[nodiscard]] bool fail() { cleanup(); return false; }
    void cleanup() noexcept {
        if (device_) vkDeviceWaitIdle(device_);
#if defined(_WIN32)
        destroy_swapchain();
#endif
        if (device_ && mapped_) vkUnmapMemory(device_, staging_memory_);
        mapped_ = nullptr;
        if (device_ && image_) vkDestroyImage(device_, image_, nullptr);
        if (device_ && image_memory_) vkFreeMemory(device_, image_memory_, nullptr);
        if (device_ && staging_buffer_) vkDestroyBuffer(device_, staging_buffer_, nullptr);
        if (device_ && staging_memory_) vkFreeMemory(device_, staging_memory_, nullptr);
        if (device_ && fence_) vkDestroyFence(device_, fence_, nullptr);
        if (device_ && command_pool_) vkDestroyCommandPool(device_, command_pool_, nullptr);
        if (device_) vkDestroyDevice(device_, nullptr);
#if defined(_WIN32)
        if (instance_ && surface_) vkDestroySurfaceKHR(instance_, surface_, nullptr);
        surface_ = VK_NULL_HANDLE;
        swapchain_recreate_pending_ = false;
        // Keep the caller-owned HWND across reinitialization; the renderer never destroys it.
#endif
        if (instance_) vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE; physical_device_ = VK_NULL_HANDLE; device_ = VK_NULL_HANDLE;
        queue_ = VK_NULL_HANDLE; command_pool_ = VK_NULL_HANDLE;
        command_buffer_ = VK_NULL_HANDLE; fence_ = VK_NULL_HANDLE;
        staging_buffer_ = VK_NULL_HANDLE; staging_memory_ = VK_NULL_HANDLE;
        image_ = VK_NULL_HANDLE; image_memory_ = VK_NULL_HANDLE;
        width_ = height_ = 0; image_initialized_ = false; present_count_ = 0;
    }

    VkInstance instance_{};
#if defined(_WIN32)
    HWND window_{};
    VkSurfaceKHR surface_{};
    VkSwapchainKHR swapchain_{};
    std::vector<VkImage> swapchain_images_{};
    VkExtent2D swapchain_extent_{};
    VkFormat swapchain_format_{VK_FORMAT_UNDEFINED};
    VkSurfaceTransformFlagBitsKHR surface_transform_{VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR};
    VkSemaphore image_available_{};
    std::vector<VkSemaphore> render_finished_{};
    bool swapchain_recreate_pending_{};
#endif
    VkPhysicalDevice physical_device_{};
    VkDevice device_{};
    VkQueue queue_{};
    std::uint32_t queue_family_{};
    VkCommandPool command_pool_{};
    VkCommandBuffer command_buffer_{};
    VkFence fence_{};
    VkBuffer staging_buffer_{};
    VkDeviceMemory staging_memory_{};
    void* mapped_{};
    VkImage image_{};
    VkDeviceMemory image_memory_{};
    std::uint32_t width_{}, height_{};
    bool image_initialized_{};
    std::uint64_t present_count_{};
};

} // namespace onix360::gpu
#endif

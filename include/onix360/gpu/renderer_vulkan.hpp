#pragma once

#include "onix360/gpu/renderer_interface.hpp"

#if defined(ONIX360_HAS_VULKAN_BACKEND)
#include <vulkan/vulkan.h>
#include <cstring>
#include <limits>
#include <vector>

namespace onix360::gpu {

// Vulkan 1.2 off-screen upload backend. This validates device/resource
// management and transfers Xenos host frames to a Vulkan image. Window
// surface/swapchain presentation and Xenos shader execution remain separate work.
class VulkanRendererBackend final : public IRendererBackend {
public:
    VulkanRendererBackend() = default;
    ~VulkanRendererBackend() override { cleanup(); }
    VulkanRendererBackend(const VulkanRendererBackend&) = delete;
    VulkanRendererBackend& operator=(const VulkanRendererBackend&) = delete;

    [[nodiscard]] RendererBackend backend() const noexcept override {
        return RendererBackend::Vulkan;
    }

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
        const VkInstanceCreateInfo instance_info{
            VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 0, nullptr};
        if (vkCreateInstance(&instance_info, nullptr, &instance_) != VK_SUCCESS)
            return fail();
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
                    VK_IMAGE_TILING_OPTIMAL, VK_IMAGE_USAGE_TRANSFER_DST_BIT,
                    0, &image_properties) != VK_SUCCESS ||
                width_ > image_properties.maxExtent.width ||
                height_ > image_properties.maxExtent.height ||
                (image_properties.sampleCounts & VK_SAMPLE_COUNT_1_BIT) == 0)
                continue;

            VkFormatProperties frame_format{};
            vkGetPhysicalDeviceFormatProperties(candidate,
                VK_FORMAT_R8G8B8A8_UNORM, &frame_format);
            if ((frame_format.optimalTilingFeatures &
                 VK_FORMAT_FEATURE_TRANSFER_DST_BIT) == 0)
                continue;
            std::uint32_t queue_count = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &queue_count, nullptr);
            std::vector<VkQueueFamilyProperties> queues(queue_count);
            vkGetPhysicalDeviceQueueFamilyProperties(candidate, &queue_count, queues.data());
            std::uint32_t graphics_family = queue_count;
            for (std::uint32_t i = 0; i < queue_count; ++i) {
                if (queues[i].queueCount > 0 &&
                    (queues[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
                    graphics_family = i;
                    break;
                }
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
        const VkDeviceCreateInfo device_info{
            VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &queue_info,
            0, nullptr, 0, nullptr, nullptr};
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
            VK_IMAGE_USAGE_TRANSFER_DST_BIT, VK_SHARING_MODE_EXCLUSIVE,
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
        if (vkWaitForFences(device_, 1, &fence_, VK_TRUE, UINT64_MAX) != VK_SUCCESS ||
            vkResetCommandBuffer(command_buffer_, 0) != VK_SUCCESS) return false;
        const VkCommandBufferBeginInfo begin{
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr,
            VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
        if (vkBeginCommandBuffer(command_buffer_, &begin) != VK_SUCCESS) return false;
        const VkImageMemoryBarrier barrier{
            VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER, nullptr,
            image_initialized_ ? VK_ACCESS_TRANSFER_WRITE_BIT : 0,
            VK_ACCESS_TRANSFER_WRITE_BIT,
            image_initialized_ ? VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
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
        if (vkEndCommandBuffer(command_buffer_) != VK_SUCCESS) return false;
        const VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr,
            0, nullptr, nullptr, 1, &command_buffer_, 0, nullptr};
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
        image_initialized_ = true;
        ++present_count_;
        return true;
    }

    [[nodiscard]] std::uint64_t present_count() const noexcept { return present_count_; }

private:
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
        if (device_ && mapped_) vkUnmapMemory(device_, staging_memory_);
        mapped_ = nullptr;
        if (device_ && image_) vkDestroyImage(device_, image_, nullptr);
        if (device_ && image_memory_) vkFreeMemory(device_, image_memory_, nullptr);
        if (device_ && staging_buffer_) vkDestroyBuffer(device_, staging_buffer_, nullptr);
        if (device_ && staging_memory_) vkFreeMemory(device_, staging_memory_, nullptr);
        if (device_ && fence_) vkDestroyFence(device_, fence_, nullptr);
        if (device_ && command_pool_) vkDestroyCommandPool(device_, command_pool_, nullptr);
        if (device_) vkDestroyDevice(device_, nullptr);
        if (instance_) vkDestroyInstance(instance_, nullptr);
        instance_ = VK_NULL_HANDLE; physical_device_ = VK_NULL_HANDLE; device_ = VK_NULL_HANDLE;
        queue_ = VK_NULL_HANDLE; command_pool_ = VK_NULL_HANDLE;
        command_buffer_ = VK_NULL_HANDLE; fence_ = VK_NULL_HANDLE;
        staging_buffer_ = VK_NULL_HANDLE; staging_memory_ = VK_NULL_HANDLE;
        image_ = VK_NULL_HANDLE; image_memory_ = VK_NULL_HANDLE;
        width_ = height_ = 0; image_initialized_ = false; present_count_ = 0;
    }

    VkInstance instance_{};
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

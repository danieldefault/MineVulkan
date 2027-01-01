#pragma once
#include <vulkan/vulkan.h>

#include <cstdint>
#include <vector>

struct Buffer {
    VkBuffer buffer = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    void* mapped = nullptr;
    VkDeviceSize size = 0;
};
struct Image {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
};

// Instância + device + fila + alocação de memória. Não conhece surface/swapchain/jogo.
struct Gpu {
    VkInstance instance = VK_NULL_HANDLE;
    VkDebugUtilsMessengerEXT messenger = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memProps{};
    VkDevice device = VK_NULL_HANDLE;
    VkQueue queue = VK_NULL_HANDLE;
    uint32_t queueFamily = 0;
    VkCommandPool cmdPool = VK_NULL_HANDLE;
    uint32_t validationErrors = 0;

    Gpu() = default;
    Gpu(const Gpu&) = delete;  // o messenger guarda &validationErrors
    Gpu& operator=(const Gpu&) = delete;

    bool createInstance(const std::vector<const char*>& platformExtensions, bool enableValidation);
    bool createDevice(VkSurfaceKHR surface);  // a surface só escolhe a fila com apresentação
    void destroyDevice();
    void destroyInstance();

    Buffer createBuffer(VkDeviceSize size, VkBufferUsageFlags usage, bool hostVisible) const;
    void destroyBuffer(Buffer& b) const;
    Image createImage(const VkImageCreateInfo& ii, VkMemoryPropertyFlags preferred, VkImageViewType viewType,
                      VkImageAspectFlags aspect) const;
    void destroyImage(Image& i) const;
    uint32_t findMemoryType(uint32_t bits, VkMemoryPropertyFlags required, VkMemoryPropertyFlags preferred = 0) const;
};

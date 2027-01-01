#include "swapchain.h"

#include <algorithm>

#include "vk_check.h"

namespace {
// Troque para false se a imagem aparecer girada em algum aparelho: o compositor
// do Android passa a fazer a rotação (custa um pouco de desempenho).
constexpr bool kUsePreRotation = true;

VkSurfaceTransformFlagBitsKHR chooseTransform(const VkSurfaceCapabilitiesKHR& caps) {
    VkSurfaceTransformFlagsKHR wanted = kUsePreRotation ? caps.currentTransform : VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
    if (caps.supportedTransforms & wanted) return static_cast<VkSurfaceTransformFlagBitsKHR>(wanted);
    return caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                                                                            : caps.currentTransform;
}

VkExtent2D chooseExtent(const VkSurfaceCapabilitiesKHR& caps, VkExtent2D fallback) {
    if (caps.currentExtent.width != 0xFFFFFFFFu) return caps.currentExtent;
    return {std::clamp(fallback.width, caps.minImageExtent.width, caps.maxImageExtent.width),
            std::clamp(fallback.height, caps.minImageExtent.height, caps.maxImageExtent.height)};
}

bool hasStencil(VkFormat f) { return f == VK_FORMAT_D24_UNORM_S8_UINT || f == VK_FORMAT_D32_SFLOAT_S8_UINT; }
}  // namespace

void Swapchain::pickDepthFormat(const Gpu& gpu) {
    // Formato de profundidade: 24 bits se possível (16 bits gera z-fighting ao longe).
    const VkFormat candidates[] = {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_X8_D24_UNORM_PACK32, VK_FORMAT_D32_SFLOAT,
                                   VK_FORMAT_D16_UNORM};
    for (VkFormat f : candidates) {
        VkFormatProperties fp;
        vkGetPhysicalDeviceFormatProperties(gpu.physical, f, &fp);
        if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            depthFormat = f;
            break;
        }
    }
}

bool Swapchain::checkLost(VkResult r, const char* call) {
    if (r != VK_ERROR_SURFACE_LOST_KHR && r != VK_ERROR_NATIVE_WINDOW_IN_USE_KHR) return false;
    if (!lost) LOGE("Surface perdida: %s devolveu %d", call, r);
    lost = true;
    return true;
}

void Swapchain::refreshDirty(const Gpu& gpu) {
    VkSurfaceCapabilitiesKHR caps;
    VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu.physical, surface, &caps);
    if (checkLost(r, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR")) return;
    VK_CHECK(r);
    VkExtent2D now = chooseExtent(caps, fallbackExtent);
    if (chooseTransform(caps) != transform_ || now.width != logicalExtent.width || now.height != logicalExtent.height)
        dirty = true;
}

bool Swapchain::create(const Gpu& gpu) {
    VkSurfaceCapabilitiesKHR caps;
    VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu.physical, surface, &caps);
    if (checkLost(r, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR")) return false;
    VK_CHECK(r);

    uint32_t fn = 0;
    r = vkGetPhysicalDeviceSurfaceFormatsKHR(gpu.physical, surface, &fn, nullptr);
    if (checkLost(r, "vkGetPhysicalDeviceSurfaceFormatsKHR")) return false;
    VK_CHECK(r);
    std::vector<VkSurfaceFormatKHR> formats(fn);
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu.physical, surface, &fn, formats.data());
    // UNORM de propósito: texturas e cores são tratadas em espaço gamma (visual "clássico").
    VkSurfaceFormatKHR chosen = formats.empty() ? VkSurfaceFormatKHR{VK_FORMAT_B8G8R8A8_UNORM, VK_COLOR_SPACE_SRGB_NONLINEAR_KHR}
                                                : formats[0];
    if (chosen.format == VK_FORMAT_UNDEFINED) chosen.format = VK_FORMAT_B8G8R8A8_UNORM;
    for (const auto& f : formats)
        if ((f.format == VK_FORMAT_R8G8B8A8_UNORM || f.format == VK_FORMAT_B8G8R8A8_UNORM) &&
            f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            chosen = f;
            break;
        }

    VkExtent2D current = chooseExtent(caps, fallbackExtent);
    if (current.width == 0 || current.height == 0) return false;  // janela minimizada

    // No Android, currentExtent vem na orientação atual; com pré-rotação de 90/270
    // o swapchain é criado na orientação nativa (dimensões trocadas).
    transform_ = chooseTransform(caps);
    bool swapped = transform_ == VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR ||
                   transform_ == VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR;
    logicalExtent = current;
    extent = swapped ? VkExtent2D{current.height, current.width} : current;
    switch (transform_) {
        case VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR: preRotation = {0, -1, 1, 0}; break;
        case VK_SURFACE_TRANSFORM_ROTATE_180_BIT_KHR: preRotation = {-1, 0, 0, -1}; break;
        case VK_SURFACE_TRANSFORM_ROTATE_270_BIT_KHR: preRotation = {0, 1, -1, 0}; break;
        default: preRotation = {1, 0, 0, 1}; break;
    }

    VkCompositeAlphaFlagBitsKHR alpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & alpha)) {
        // Muitos drivers Android só expõem INHERIT.
        const VkCompositeAlphaFlagBitsKHR options[] = {VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR,
                                                       VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                                                       VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR};
        for (auto o : options)
            if (caps.supportedCompositeAlpha & o) { alpha = o; break; }
    }

    uint32_t imageCount = std::max(caps.minImageCount + 1, 3u);
    if (caps.maxImageCount > 0) imageCount = std::min(imageCount, caps.maxImageCount);

    VkSwapchainKHR old = handle;
    VkSwapchainCreateInfoKHR sci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sci.surface = surface;
    sci.minImageCount = imageCount;
    sci.imageFormat = chosen.format;
    sci.imageColorSpace = chosen.colorSpace;
    sci.imageExtent = extent;
    sci.imageArrayLayers = 1;
    sci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    sci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sci.preTransform = transform_;
    sci.compositeAlpha = alpha;
    sci.presentMode = VK_PRESENT_MODE_FIFO_KHR;  // vsync, sempre disponível, economiza bateria
    sci.clipped = VK_TRUE;
    sci.oldSwapchain = old;
    handle = VK_NULL_HANDLE;
    r = vkCreateSwapchainKHR(gpu.device, &sci, nullptr, &handle);
    if (old) vkDestroySwapchainKHR(gpu.device, old, nullptr);  // foi aposentado mesmo se a criação falhou
    if (checkLost(r, "vkCreateSwapchainKHR")) return false;
    if (r == VK_ERROR_INITIALIZATION_FAILED) {  // recusa do driver, p. ex. janela mudou depois da consulta
        LOGW("vkCreateSwapchainKHR: %d; tentando de novo", r);
        return false;
    }
    VK_CHECK(r);

    if (chosen.format != colorFormat) {
        if (renderPass) vkDestroyRenderPass(gpu.device, renderPass, nullptr);
        colorFormat = chosen.format;
        createRenderPass(gpu);
    }

    uint32_t n = 0;
    vkGetSwapchainImagesKHR(gpu.device, handle, &n, nullptr);
    images.resize(n);
    vkGetSwapchainImagesKHR(gpu.device, handle, &n, images.data());

    VkImageCreateInfo ii{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ii.imageType = VK_IMAGE_TYPE_2D;
    ii.format = depthFormat;
    ii.extent = {extent.width, extent.height, 1};
    ii.mipLevels = 1;
    ii.arrayLayers = 1;
    ii.samples = VK_SAMPLE_COUNT_1_BIT;
    ii.tiling = VK_IMAGE_TILING_OPTIMAL;
    ii.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSIENT_ATTACHMENT_BIT;
    ii.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    // Em GPUs tile-based a profundidade nunca sai da memória on-chip.
    depth = gpu.createImage(ii, VK_MEMORY_PROPERTY_LAZILY_ALLOCATED_BIT, VK_IMAGE_VIEW_TYPE_2D,
                            VK_IMAGE_ASPECT_DEPTH_BIT | (hasStencil(depthFormat) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0));

    views.resize(n);
    framebuffers.resize(n);
    renderFinished.resize(n);
    for (uint32_t i = 0; i < n; ++i) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = images[i];
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = colorFormat;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VK_CHECK(vkCreateImageView(gpu.device, &vi, nullptr, &views[i]));
        VkImageView atts[] = {views[i], depth.view};
        VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fi.renderPass = renderPass;
        fi.attachmentCount = 2;
        fi.pAttachments = atts;
        fi.width = extent.width;
        fi.height = extent.height;
        fi.layers = 1;
        VK_CHECK(vkCreateFramebuffer(gpu.device, &fi, nullptr, &framebuffers[i]));
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(gpu.device, &si, nullptr, &renderFinished[i]));
    }
    dirty = false;
    LOGI("Swapchain %ux%u (lógico %ux%u), %u imagens, transform=%d", extent.width, extent.height,
         logicalExtent.width, logicalExtent.height, n, static_cast<int>(transform_));
    return true;
}

void Swapchain::destroyTargets(const Gpu& gpu) {
    for (auto fb : framebuffers) vkDestroyFramebuffer(gpu.device, fb, nullptr);
    for (auto v : views) vkDestroyImageView(gpu.device, v, nullptr);
    for (auto s : renderFinished) vkDestroySemaphore(gpu.device, s, nullptr);
    framebuffers.clear();
    views.clear();
    renderFinished.clear();
    images.clear();
    gpu.destroyImage(depth);
}

void Swapchain::destroySurface(const Gpu& gpu) {
    destroyTargets(gpu);
    if (handle) vkDestroySwapchainKHR(gpu.device, handle, nullptr);
    handle = VK_NULL_HANDLE;
    if (surface) vkDestroySurfaceKHR(gpu.instance, surface, nullptr);
    surface = VK_NULL_HANDLE;
    lost = false;
}

void Swapchain::createRenderPass(const Gpu& gpu) {
    VkAttachmentDescription atts[2]{};
    atts[0].format = colorFormat;
    atts[0].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[0].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    atts[0].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    atts[0].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    atts[0].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[0].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    atts[0].finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    atts[1].format = depthFormat;
    atts[1].samples = VK_SAMPLE_COUNT_1_BIT;
    atts[1].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    atts[1].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;  // não escreve a profundidade de volta na RAM
    atts[1].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    atts[1].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    atts[1].initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    atts[1].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;

    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference depthRef{1, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sub.colorAttachmentCount = 1;
    sub.pColorAttachments = &colorRef;
    sub.pDepthStencilAttachment = &depthRef;

    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT;
    dep.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT;

    VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rpi.attachmentCount = 2;
    rpi.pAttachments = atts;
    rpi.subpassCount = 1;
    rpi.pSubpasses = &sub;
    rpi.dependencyCount = 1;
    rpi.pDependencies = &dep;
    VK_CHECK(vkCreateRenderPass(gpu.device, &rpi, nullptr, &renderPass));
}

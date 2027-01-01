#include "renderer.h"

#include <algorithm>
#include <cstring>

#include "vk_check.h"

namespace {
constexpr uint32_t kMaxUiVertices = 16384;
#ifdef __ANDROID__
constexpr uint32_t kGeometryCheckFrames = 30;
#endif
}  // namespace

void Renderer::createFrames() {
    for (auto& f : frames_) {
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = gpu_.cmdPool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        VK_CHECK(vkAllocateCommandBuffers(gpu_.device, &ai, &f.cmd));
        VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VK_CHECK(vkCreateFence(gpu_.device, &fci, nullptr, &f.fence));
        VkSemaphoreCreateInfo sci{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VK_CHECK(vkCreateSemaphore(gpu_.device, &sci, nullptr, &f.imageAvailable));
        f.uiBuffer = gpu_.createBuffer(sizeof(UiVertex) * kMaxUiVertices, VK_BUFFER_USAGE_VERTEX_BUFFER_BIT, true);
    }
}

bool Renderer::createSwapchain() {
    if (!sc_.create(gpu_)) return false;
    pipes_.build(gpu_.device, sc_.renderPass, sc_.colorFormat);
    return true;
}

bool Renderer::attachSurface(VkSurfaceKHR surface, uint32_t fallbackWidth, uint32_t fallbackHeight) {
    sc_.surface = surface;
    sc_.fallbackExtent = {fallbackWidth, fallbackHeight};
    if (!gpu_.device) {
        if (!gpu_.createDevice(surface)) return false;
        createFrames();
        chunks_.create(gpu_);
        textures_.create(gpu_);
        pipes_.createLayouts(gpu_.device, textures_.setLayout);
        sc_.pickDepthFormat(gpu_);
    }
    VkBool32 present = VK_FALSE;
    VkResult r = vkGetPhysicalDeviceSurfaceSupportKHR(gpu_.physical, gpu_.queueFamily, sc_.surface, &present);
    if (sc_.checkLost(r, "vkGetPhysicalDeviceSurfaceSupportKHR")) return true;
    if (!present) {
        LOGE("Fila não suporta apresentação nesta surface");
        return false;
    }
    sc_.dirty = true;  // se falhar aqui, beginFrame() tenta de novo
    createSwapchain();
    return true;
}

void Renderer::notifyResize(uint32_t fallbackWidth, uint32_t fallbackHeight) {
    sc_.fallbackExtent = {fallbackWidth, fallbackHeight};
    sc_.dirty = true;
}

void Renderer::detachSurface() {
    if (gpu_.device) vkDeviceWaitIdle(gpu_.device);
    sc_.destroySurface(gpu_);
}

bool Renderer::beginFrame() {
    if (!sc_.surface || !gpu_.device || sc_.lost) return false;
#ifdef __ANDROID__
    // Até o Android 9, girar 180° (paisagem -> paisagem invertida) não gera evento nem SUBOPTIMAL.
    if (presentedFrames_ % kGeometryCheckFrames == 0) checkGeometry_ = true;
#endif
    if (checkGeometry_ && !sc_.dirty) sc_.refreshDirty(gpu_);
    checkGeometry_ = false;
    if (sc_.lost) return false;
    if (sc_.dirty) {
        vkDeviceWaitIdle(gpu_.device);
        sc_.destroyTargets(gpu_);
        if (!createSwapchain()) return false;
    }
    Frame& f = frames_[frameIndex_];
    VK_CHECK(vkWaitForFences(gpu_.device, 1, &f.fence, VK_TRUE, UINT64_MAX));
    for (auto& b : f.garbage) gpu_.destroyBuffer(b);
    f.garbage.clear();

    VkResult r = vkAcquireNextImageKHR(gpu_.device, sc_.handle, UINT64_MAX, f.imageAvailable, VK_NULL_HANDLE, &currentImage_);
    if (!checkPresentation(r, "vkAcquireNextImageKHR")) return false;  // fence segue sinalizada, semáforo livre
    VK_CHECK(vkResetFences(gpu_.device, 1, &f.fence));
    frameActive_ = true;
    return true;
}

bool Renderer::checkPresentation(VkResult r, const char* call) {
    if (r == VK_SUCCESS) return true;
    if (r == VK_SUBOPTIMAL_KHR) {
        // Não recria direto: há surfaces em que ele volta a cada present, mesmo após recriar.
        checkGeometry_ = true;
        return true;
    }
    if (sc_.checkLost(r, call)) return false;
    if (r != VK_ERROR_OUT_OF_DATE_KHR) LOGE("%s: %d", call, r);
    sc_.dirty = true;
    return false;
}

void Renderer::requireFrame(const char* call) const {
    if (frameActive_) return;
    LOGE("%s fora de beginFrame()/endFrame()", call);
    std::abort();
}

void Renderer::uploadChunkMesh(int cx, int cz, const ChunkMesh& mesh) {
    requireFrame("uploadChunkMesh");
    chunks_.upload(gpu_, frames_[frameIndex_].garbage, cx, cz, mesh);
}

void Renderer::freeChunkMesh(int64_t key) {
    requireFrame("freeChunkMesh");
    chunks_.free(frames_[frameIndex_].garbage, key);
}

void Renderer::recordFrame(Frame& f, uint32_t imageIndex, const CameraParams& cam, const std::vector<UiVertex>& ui) {
    VkCommandBuffer cmd = f.cmd;
    VK_CHECK(vkResetCommandBuffer(cmd, 0));
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    VK_CHECK(vkBeginCommandBuffer(cmd, &bi));

    VkClearValue clears[2];
    clears[0].color = {{cam.fogColor[0], cam.fogColor[1], cam.fogColor[2], 1.0f}};
    clears[1].depthStencil = {1.0f, 0};
    VkRenderPassBeginInfo rbi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    rbi.renderPass = sc_.renderPass;
    rbi.framebuffer = sc_.framebuffers[imageIndex];
    rbi.renderArea = {{0, 0}, sc_.extent};
    rbi.clearValueCount = 2;
    rbi.pClearValues = clears;
    vkCmdBeginRenderPass(cmd, &rbi, VK_SUBPASS_CONTENTS_INLINE);

    VkViewport viewport{0, 0, static_cast<float>(sc_.extent.width), static_cast<float>(sc_.extent.height), 0.0f, 1.0f};
    VkRect2D scissor{{0, 0}, sc_.extent};
    vkCmdSetViewport(cmd, 0, 1, &viewport);
    vkCmdSetScissor(cmd, 0, 1, &scissor);

    lastDrawnChunks_ = chunks_.draw(cmd, pipes_, textures_.set, cam, sc_.preRotation);

    // --- interface
    uint32_t uiCount = static_cast<uint32_t>(std::min<size_t>(ui.size(), kMaxUiVertices));
    if (uiCount > 0) {
        std::memcpy(f.uiBuffer.mapped, ui.data(), uiCount * sizeof(UiVertex));
        UiPush up{};
        up.scale[0] = 2.0f / static_cast<float>(sc_.logicalExtent.width);
        up.scale[1] = 2.0f / static_cast<float>(sc_.logicalExtent.height);
        up.rot[0] = sc_.preRotation.a;
        up.rot[1] = sc_.preRotation.b;
        up.rot[2] = sc_.preRotation.c;
        up.rot[3] = sc_.preRotation.d;
        vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipes_.ui);
        vkCmdPushConstants(cmd, pipes_.uiLayout, VK_SHADER_STAGE_VERTEX_BIT, 0, sizeof(UiPush), &up);
        VkDeviceSize offset = 0;
        vkCmdBindVertexBuffers(cmd, 0, 1, &f.uiBuffer.buffer, &offset);
        vkCmdDraw(cmd, uiCount, 1, 0, 0);
    }

    vkCmdEndRenderPass(cmd);
    VK_CHECK(vkEndCommandBuffer(cmd));
}

void Renderer::endFrame(const CameraParams& cam, const std::vector<UiVertex>& ui) {
    if (!frameActive_) return;
    frameActive_ = false;
    Frame& f = frames_[frameIndex_];
    recordFrame(f, currentImage_, cam, ui);

    VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &f.imageAvailable;
    si.pWaitDstStageMask = &waitStage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &f.cmd;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &sc_.renderFinished[currentImage_];
    VK_CHECK(vkQueueSubmit(gpu_.queue, 1, &si, f.fence));

    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &sc_.renderFinished[currentImage_];
    pi.swapchainCount = 1;
    pi.pSwapchains = &sc_.handle;
    pi.pImageIndices = &currentImage_;
    VkResult r = vkQueuePresentKHR(gpu_.queue, &pi);
    if (checkPresentation(r, "vkQueuePresentKHR")) ++presentedFrames_;

    frameIndex_ = (frameIndex_ + 1) % kFramesInFlight;
}

void Renderer::shutdown() {
    detachSurface();
    if (gpu_.device) {
        chunks_.destroy(gpu_);
        for (auto& f : frames_) {
            for (auto& b : f.garbage) gpu_.destroyBuffer(b);
            f.garbage.clear();
            gpu_.destroyBuffer(f.uiBuffer);
            vkDestroyFence(gpu_.device, f.fence, nullptr);
            vkDestroySemaphore(gpu_.device, f.imageAvailable, nullptr);
        }
        textures_.destroy(gpu_);
        pipes_.destroy(gpu_.device);
        vkDestroyRenderPass(gpu_.device, sc_.renderPass, nullptr);
        gpu_.destroyDevice();
    }
    gpu_.destroyInstance();
}

#pragma once
// Só para os .cpp de src/render (usa LOGE).
#include <vulkan/vulkan.h>

#include <cstdlib>

#include "core/log.h"

#define VK_CHECK(expr)                                                         \
    do {                                                                       \
        VkResult r_ = (expr);                                                  \
        if (r_ != VK_SUCCESS) {                                                \
            LOGE("Vulkan: %s falhou (%d) em %s:%d", #expr, r_, __FILE__, __LINE__); \
            std::abort();                                                      \
        }                                                                      \
    } while (0)

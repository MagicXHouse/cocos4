#pragma once
#include "scene/instance-table/ClientFlight.h"

#if CC_S3_DIRECT_CLIENT
#include "volk.h"

namespace cc::gfx {

// The direct queue remains the owner of the pool and its normal reset.
// Use the actual VkSubmitInfo and the last fence allocated for this slot.
template<class Device>
bool submitCamera(render::ClientFlight &flight, Device *device, const void *queue, VkQueue handle,
                  const VkSubmitInfo &info, VkFence fence, VkResult *accepted = nullptr) noexcept {
    if (!flight.live() || flight.owner.device != device || !handle || !info.commandBufferCount ||
        !info.pCommandBuffers || !fence) return false;
    for (uint32_t i = 0; i < info.commandBufferCount; ++i) {
        if (!info.pCommandBuffers[i]) return false;
    }
    auto *pool = device->gpuFencePool();
    if (!pool || !pool->size() || !device->gpuDevice()) return false;
    const auto slot = device->gpuDevice()->curBackBufferIndex;
    const auto logical = device->gpuDevice()->vkDevice;
    const auto index = pool->size() - 1;
    if (!logical || pool->data()[index] != fence || vkGetFenceStatus(logical, fence) != VK_NOT_READY) return false;
    if (!flight.finish(queue, pool, slot, index, [&] {
            const auto result = vkQueueSubmit(handle, 1, &info, fence);
            if (accepted) *accepted = result;
            return result == VK_SUCCESS;
        }, [&] {
            VkResult result{};
            for (unsigned attempt = 0; attempt < 8; ++attempt) {
                result = vkWaitForFences(logical, 1, &fence, VK_TRUE, 1000000000ULL);
                if (result != VK_TIMEOUT) break;
            }
            return result == VK_SUCCESS && device->gpuFencePool() == pool &&
                   device->gpuDevice()->vkDevice == logical && device->gpuDevice()->curBackBufferIndex == slot &&
                   pool->size() == index + 1 && pool->data()[index] == fence;
        })) return false;
#if CC_USE_RENDER_BASELINE
    std::fprintf(stderr, "S3 completed acquisition=%llu slot=%u index=%u submits=%u\n",
                 static_cast<unsigned long long>(flight.serial), slot, index, flight.completed);
#endif
    return true;
}
} // namespace cc::gfx
#endif

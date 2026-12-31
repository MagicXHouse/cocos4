#pragma once
#include "scene/instance-table/ClientFlight.h"

#if CC_S3_DIRECT_CLIENT
#include "VKDevice.h"
#include "VKCommandBuffer.h"
#include "VKQueue.h"
#include "VKSwapchain.h"

namespace cc::gfx {

// Only one direct Windows surface on the paired engine thread. Both acquire
// and render use host-observed fences. No binary signal is lent to WSI.
struct VKClientFrame final {
    using Flight = render::ClientFlight;
    CCVKDevice *device{};
    CCVKSwapchain *surface{};
    CCVKQueue *queue{};
    VkSwapchainKHR chain{};
    uint32_t generation{};
    uint32_t image{};
    uint32_t slot{};
    VkFence acquired{};
    VkFence submitted{};
    uint32_t submits{};
    bool suboptimal{};
    bool barriers{};
    static inline thread_local bool additionalCommands{};

    static void prepareSubmit(CCVKDevice *owner, CCVKQueue *submitter) noexcept;
    static void finishTransfers() noexcept {
        auto *hub = active.device->gpuTransportHub();
        if (!hub->empty(true)) Flight::fatal("unexpected pending window barrier");
        // End the existing resource package, submit and wait its own fence.
        if (!hub->empty(false)) hub->checkIn([](CCVKGPUCommandBuffer *) {}, true);
    }

    static thread_local VKClientFrame active;

    bool matches() const noexcept {
        return surface && device && queue && Flight::imageSerial &&
               Flight::acquired.serial == Flight::imageSerial &&
               Flight::acquired.device == device && Flight::acquired.queue == queue &&
               Flight::acquired.swapchain == surface && Flight::acquired.slot == slot &&
               Flight::acquired.pool == device->gpuFencePool() && acquired &&
               surface->getGeneration() == generation && surface->gpuSwapchain() &&
               surface->gpuSwapchain()->vkSwapchain == chain &&
               surface->gpuSwapchain()->curImageIndex == image &&
               device->gpuDevice()->curBackBufferIndex == slot && device->getQueue() == queue;
    }
    static void cancel() noexcept {
        if (active.surface) active.surface->retireCameraImage();
    }
    static void forgetImage() noexcept;
    static void release(bool presented) noexcept {
#if CC_USE_RENDER_BASELINE
        std::fprintf(stderr, "S3 WSI serial=%llu generation=%u image=%u slot=%u submits=%u outcome=%u presented=%u\n",
                     static_cast<unsigned long long>(Flight::imageSerial), active.generation, active.image,
                     active.slot, active.submits, unsigned(Flight::outcome), unsigned(presented));
#endif
        forgetImage();
        active = {};
        Flight::cancelImage = nullptr;
        Flight::invalidate();
    }

    // Called before the old images disappear, even during a JS resize.
    static void detach(CCVKSwapchain *owner) noexcept {
        if (active.surface != owner) return;
        finishTransfers();
        auto *device = active.device;
        if (device->gpuDevice()->curBackBufferIndex != active.slot)
            Flight::fatal("retiring wrong slot");
        device->gpuFencePool()->reset();
        // Every destroySwapchain caller has waited all outstanding fences.
        // No present() will rotate/clear this abandoned slot.
        active.queue->_numDrawCalls = 0;
        active.queue->_numInstances = 0;
        active.queue->_numTriangles = 0;
        auto *primary = static_cast<CCVKCommandBuffer *>(device->getCommandBuffer());
        if (!additionalCommands && primary && primary->idleForCamera()) {
            // A destroyed chain returns to slot zero, so the next request
            // need not see a slot change. Recycle only this completed slot.
            device->gpuDevice()->getCommandBufferPool()->reset();
            device->gpuRecycleBin()->clear();
            device->gpuStagingBufferPool()->reset();
        }
        release(false);
    }
};
inline thread_local VKClientFrame VKClientFrame::active{};
} // namespace cc::gfx
#endif

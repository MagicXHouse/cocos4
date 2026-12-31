#pragma once

#include "InstanceTableStartup.h"

#if CC_USE_RENDER_INSTANCE_TABLE && defined(_WIN32) && defined(CC_USE_VULKAN) && !defined(CC_SERVER_MODE) && \
    defined(CC_S3_PAIRED_DIRECT_VULKAN) && CC_S3_PAIRED_DIRECT_VULKAN
    #define CC_S3_DIRECT_CLIENT 1
#else
    #define CC_S3_DIRECT_CLIENT 0
#endif

#if CC_S3_DIRECT_CLIENT
#include <cstdio>
#include <cstdlib>

namespace cc::render {

// Private to the paired direct queue. A slot index is never a completion
// token. No flight, fence or resource borrow crosses a call back into JS.
class ClientFlight final {
public:
    struct Acquisition {
        const void *device{};
        const void *queue{};
        const void *swapchain{};
        const void *commands{};
        const void *pool{};
        uint32_t slot{};
        uint64_t serial{};
    };

    static inline thread_local ClientFlight *current{};
    static thread_local Acquisition acquired;
    static inline thread_local bool failedAcquire{};

    // Lives beyond the executor and its read borrows, until Root has
    // returned the exact image (or the swapchain has been retired).
    enum class Outcome { Acquired, Cleanup, Prefix, Complete, Failed };
    static inline thread_local Outcome outcome{Outcome::Acquired};
    static inline thread_local uint64_t imageSerial{};
    static inline thread_local uint64_t presenting{};
    static inline thread_local void (*cancelImage)() noexcept = nullptr;

    static bool canPresent(uint64_t serial) noexcept {
        return serial && acquired.serial == serial && outcome == Outcome::Complete &&
               (!imageSerial || serial == imageSerial);
    }
    static void cancel() noexcept {
        if (cancelImage) cancelImage();
        invalidate();
        imageSerial = 0;
        cancelImage = nullptr;
    }

    static void invalidate() noexcept {
        acquired = {};
        if (current) current->valid = false;
    }

    static void acquire(Acquisition input) noexcept {
        namespace boot = scene::instanceTableStartup;
        invalidate();
        if (current || !boot::onBootstrapThread() || !boot::clientPaired() || next == UINT64_MAX) return;
        outcome = Outcome::Acquired;
        input.serial = ++next;
        acquired = input;
    }

    static bool matches(uint64_t serial, const void *device, const void *queue, const void *chain,
                        const void *commands, const void *pool, uint32_t slot) noexcept {
        return serial && acquired.serial == serial && device && queue && chain && commands && pool &&
               acquired.device == device && acquired.queue == queue && acquired.swapchain == chain &&
               acquired.commands == commands && acquired.pool == pool && acquired.slot == slot;
    }

    void open() noexcept {
        if (current || !acquired.serial || serial) return;
        owner = acquired;
        serial = owner.serial;
        current = this;
        valid = true;
    }

    ClientFlight() = default;
    ClientFlight(const ClientFlight &) = delete;
    ClientFlight &operator=(const ClientFlight &) = delete;
    ~ClientFlight() {
        if (current != this) return;
        if (pending || (recording && !completed && outcome != Outcome::Failed)) fatal("missing completion");
        current = nullptr;
    }

    void dismiss() noexcept {
        if (live() && !recording && !pending) {
            current = nullptr;
        }
    }

    // Only after vkQueueSubmit explicitly rejected the entire submission.
    void rejected() noexcept {
        pending = false;
        valid = false;
        outcome = Outcome::Failed;
    }

    bool live() const noexcept {
        return current == this && valid && owner.serial == acquired.serial;
    }

    // Use the queue's exact submit fence, before returning ownership to the
    // caller. Rejection and incomplete work never count as completion.
    template<class Submit, class Wait>
    bool finish(const void *queue, const void *pool, uint32_t slot, uint32_t index,
                Submit submit, Wait wait) noexcept {
        if (!live() || pending || !recording || owner.queue != queue || owner.pool != pool ||
            owner.slot != slot || completed == UINT32_MAX || (completed && index <= lastIndex)) return false;
        pending = true;
        if (!submit() || !wait()) return false;
        pending = false;
        lastIndex = index;
        ++completed;
        return live();
    }

    [[noreturn]] static void fatal(const char *where) noexcept {
        scene::instanceTableStartup::stop(scene::instanceTableStartup::Reason::SupportLost);
        std::fprintf(stderr, "S3 direct Vulkan completion failure at %s\n", where);
        std::abort();
    }

    Acquisition owner{};
    uint64_t serial{};
    uint32_t completed{};
    bool recording{};

private:
    static inline thread_local uint64_t next{};
    bool valid{};
    bool pending{};
    uint32_t lastIndex{};
};

inline thread_local ClientFlight::Acquisition ClientFlight::acquired{};
} // namespace cc::render
#endif

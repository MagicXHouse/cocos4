#pragma once
#include "ClientFlight.h"

#if CC_S3_DIRECT_CLIENT
#include <string>
namespace cc::render {

// One Root call, one synchronous script build, one use of the same graph.
// Do not keep a scene, model, row or table read ticket across the JS call.
class ClientCameraFrame final {
public:
    enum class Phase { BeforeRender, Offered, Building, Setup, Ended, Ready, Executing, Invalid };
    static inline thread_local ClientCameraFrame *current{};

    ClientCameraFrame(const void *host, const void *runtime, const void *list) noexcept
    : root(host), pipeline(runtime), cameras(list), acquisition(ClientFlight::acquired.serial) {
        if (current) {
            current->invalidate();
        } else if (scene::instanceTableStartup::clientPaired() &&
                   scene::instanceTableStartup::onBootstrapThread() && next != UINT64_MAX) {
            generation = ++next;
            current = this;
        }
    }
    ~ClientCameraFrame() {
        if (current == this) current = nullptr;
    }
    ClientCameraFrame(const ClientCameraFrame &) = delete;
    ClientCameraFrame &operator=(const ClientCameraFrame &) = delete;

    bool offer() noexcept { return transition(Phase::BeforeRender, Phase::Offered); }
    bool start(const void *runtime, const void *list, const void *target) noexcept {
        if (runtime != pipeline || list != cameras || !target) return invalidate();
        graph = target;
        return transition(Phase::Offered, Phase::Building);
    }
    bool begin(const void *target) noexcept {
        if (graph != target) return invalidate();
        return transition(Phase::Building, Phase::Setup);
    }
    bool end(const void *target, size_t size) noexcept {
        if (graph != target) return invalidate();
        vertices = size;
        return transition(Phase::Setup, Phase::Ended);
    }
    bool finish(bool built, size_t size) noexcept {
        if (!built || size != vertices || acquisition != ClientFlight::acquired.serial ||
            !scene::instanceTableStartup::clientPaired()) return invalidate();
        return transition(Phase::Ended, Phase::Ready);
    }
    bool take(const void *runtime, const void *target, size_t size) noexcept {
        if (pipeline != runtime || graph != target || vertices != size) return invalidate();
        return transition(Phase::Ready, Phase::Executing);
    }
    bool executing() const noexcept {
        return current == this && phase == Phase::Executing && generation && generation == next &&
               (!publication || publication == scene::instanceTableStartup::clientBinding()) &&
               scene::instanceTableStartup::onBootstrapThread() && scene::instanceTableStartup::clientPaired();
    }
    bool invalidate() noexcept {
        phase = Phase::Invalid;
        return false;
    }
    const void *const root;
    const void *const pipeline;
    const void *const cameras;
    const uint64_t acquisition;
    uint64_t generation{};
    uint64_t publication{};
    bool windowStored{};
    uint32_t quadBinding{UINT32_MAX};
    bool needsQuad{};
    bool producerStored{};
    bool drewQuad{};
    std::string consumerInputs;

private:
    static inline thread_local uint64_t next{};
    Phase phase{Phase::BeforeRender};
    const void *graph{};
    size_t vertices{};
    bool transition(Phase from, Phase to) noexcept {
        if (current != this || phase != from || !generation || generation != next) return invalidate();
        phase = to;
        return true;
    }
};
} // namespace cc::render
#endif

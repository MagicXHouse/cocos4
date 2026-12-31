#pragma once

#include "base/RenderInstanceTableConfig.h"

#if CC_USE_RENDER_INSTANCE_TABLE
#include <cstdint>

namespace cc {
namespace scene {
class Camera;
class RenderScene;
} // namespace scene

namespace render {
class NativePipeline;

// One synchronous native dispatch. Counts describe this invocation only.
// A rejection before execution has no side effects on the caller's graph.
// Once executed, the caller must never replay it, including on fallback.
struct CameraDispatch {
    enum class Reason : uint8_t {
        UnsupportedDevice, Inactive, Nested, InvalidScene, CustomWork, InvalidTarget,
        Maintain, Verify, Candidate, NoAdmission, Storage, InvalidQuery, Identity, Interrupted
    };
    Reason reason{Reason::UnsupportedDevice};
    bool executed{}; // entered the executor, even when aborted
    bool aborted{};  // lost exclusive access, no retry or further consumption
    uint32_t oldScans{};
    uint32_t compared{};
    uint32_t selected{};
    uint32_t rejected{};
    uint32_t queues{};
    uint32_t recordings{};
};

// Engine-only offscreen pass. No script binding, external graph or callback.
// The caller is the synchronous owner of the scene and its assets until
// return. Requires the original single-thread bootstrap and native device.
// Accepts one to three registered cameras (repetition allowed), separate
// external color textures and the default transparent phase. The capability
// agreement is decided before any scene construction, never by this call.
class NativeCameraPass final {
public:
    struct View {
        const scene::Camera *camera;
        const char *colorTarget;
    };
    static CameraDispatch execute(NativePipeline &pipeline, const scene::RenderScene &scene,
                                  const View *views, uint32_t count);
};
} // namespace render
} // namespace cc
#endif

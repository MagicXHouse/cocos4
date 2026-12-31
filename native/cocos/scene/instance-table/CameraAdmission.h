#pragma once

#include "base/RenderInstanceTableConfig.h"

#if CC_USE_RENDER_INSTANCE_TABLE
#include "renderer/pipeline/custom/NativeCameraPass.h"

namespace cc::render {

class NativePipeline;
struct SceneCulling;
struct RenderGraph;

// Synchronous, non-owning, one claim per executor invocation. A nested
// invocation permanently revokes the enclosing claim. This protects only
// this closed pass. The legacy executor has its original lifetime constraints.
class CameraAdmission final {
public:
    static bool claim(const NativePipeline &pipeline, const RenderGraph &graph, const SceneCulling &target) noexcept {
        auto *call = current;
        if (!call || !call->offered) return false;
        call->offered = false;
        call->claimed = !call->interrupted && &pipeline == call->pipeline &&
                        &graph == call->graph && &target == call->target && call->validSource();
        return call->claimed;
    }

    // A legacy list borrows pointers from the scene. After a new interruption
    // there is no guarantee the list still names the same registrations.
    static bool beginLegacyScan(const SceneCulling &target) noexcept {
        if (auto *result = report(target)) {
            if (!intact(target)) return false;
            current->legacyStarted = true;
            ++result->oldScans;
        }
        return true;
    }

    static bool consuming(const SceneCulling &target) noexcept {
        if (!current || current->target != &target) return false;
        // Diagnostics include safe legacy fallback. This never grants a claim.
        if (current->dispatch) return current->selectionClosed && !current->dispatch->aborted;
        return current->claimed && !current->interrupted;
    }

    static CameraDispatch *report(const SceneCulling &target) noexcept {
        return current && current->target == &target ? current->dispatch : nullptr;
    }

    // Losing graph ownership differs from rejecting an identity. In the
    // former case even a legacy retry could use invalid resources.
    static bool intact(const SceneCulling &target, bool checkResources = false) noexcept {
        auto *result = report(target);
        if (!result) return true;
        if (result->aborted) return false;
        if (current->validSource(checkResources || (current->interrupted && !current->selectionClosed))) return true;
        current->abortDispatch();
        return false;
    }

    // Close once for the whole graph, before publishing any query. A nested
    // request before the first old scan can leave a safe old route. Any later one
    // stops the executor, including when the selected route was already old.
    static bool closeSelection(const SceneCulling &target) noexcept {
        if (!intact(target)) return false;
        if (auto *result = report(target)) {
            current->selectionClosed = true;
            if (current->interrupted) result->reason = CameraDispatch::Reason::Interrupted;
        }
        return true;
    }

    static bool authorized(const SceneCulling &target) noexcept {
        return current && current->target == &target && current->claimed &&
               !current->interrupted && intact(target);
    }

private:
    friend class NativePipeline;
    friend class NativeCameraPass;
    CameraAdmission(const NativePipeline &p, const RenderGraph &g, const SceneCulling &t) noexcept
    : outer(current), pipeline(&p), graph(&g), target(&t) {
        if (outer) {
            outer->interrupt();
            interrupted = true;
        }
        current = this;
    }
    ~CameraAdmission() { current = outer; }
    CameraAdmission(const CameraAdmission &) = delete;
    CameraAdmission &operator=(const CameraAdmission &) = delete;

    inline static thread_local CameraAdmission *current{};
    CameraAdmission *const outer;
    const NativePipeline *const pipeline;
    const RenderGraph *const graph;
    const SceneCulling *const target;
    void abortDispatch() noexcept {
        dispatch->aborted = true;
        dispatch->reason = CameraDispatch::Reason::Interrupted;
    }
    void interrupt() noexcept {
        interrupted = true;
        if (!dispatch) return;
        if (selectionClosed || legacyStarted) abortDispatch();
        else dispatch->reason = CameraDispatch::Reason::Interrupted;
    }
    bool validSource(bool checkResources = false) const noexcept {
        return !dispatch || (source && validate && validate(source, *pipeline, *graph, checkResources));
    }
    const void *source{};
    bool (*validate)(const void *, const NativePipeline &, const RenderGraph &, bool) noexcept {};
    CameraDispatch *dispatch{};
    bool legacyStarted{};
    bool selectionClosed{};
    bool interrupted{}; // sticky revocation of the candidate, never cleared by fallback
    bool offered{};
    bool claimed{};
};

} // namespace cc::render
#endif

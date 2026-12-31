#pragma once

#include "base/RenderInstanceTableConfig.h"
#if CC_USE_RENDER_INSTANCE_TABLE
#include "InstanceTable.h"
#include "InstanceTableStartup.h"
#include "ScenePreparation.h"

namespace cc {
class Mesh;
class Node;
namespace scene {
class Model;
class RenderScene;
class InstanceAction;
class CameraHandoff;
class Camera;

// Internal to the audited construction path. The host supplies the actual completed
// build, not a requested table classification. No ownership crosses a callback.
struct InstanceBuild {
    enum class Source : uint8_t { Unknown, MeshRenderer, DirectGeometry, Skinned, Terrain, Particle, UIMesh };
    Source source{Source::Unknown};
    Model *model{};
    const Node *node{};
    const Mesh *mesh{};
    uint64_t lease{};
    uint64_t build{};
};

struct Registration {
    uint64_t lifetime{};
    uint64_t lease{};
    uint64_t build{};
    InstanceTable::Handle handle{};
    // A non-static rebind may keep both lease and build. Bind this receipt
    // to the unique attach action, without inventing a table handle.
    uint64_t specialSerial{};
};

class SceneInstances final {
public:
    using Kind = ScenePreparation::Kind;
    struct Metrics {
        uint64_t candidates{}, commits{}, revocations{}, shifts{}, additionalComparisons{};
        uint64_t requests{}, batches{}, inspected{}, changed{}, bytes{}, copied{}, failures{};
        uint64_t columnsCapacity{}, indexCapacity{}, activeBytes{};
    };
    static bool active() noexcept { return instanceTableStartup::status().active(); }
    static void stop() noexcept;
    static void constructed(RenderScene &scene) noexcept;
    static void interrupt(const RenderScene *scene) noexcept;
    static void close(RenderScene &scene) noexcept;
    static void dispose(RenderScene &scene) noexcept;
    static void checkTree(bool enabled) noexcept;
    static const SceneInstances *current(const RenderScene &scene) noexcept;
    uint64_t lifetime() const noexcept { return _lifetime; }
    Kind kind(size_t i) const noexcept;
    InstanceTable::Handle handle(size_t i) const noexcept;
    bool contains(InstanceTable::Handle h) const noexcept;
    Metrics metrics() const noexcept;
    ScenePreparation::Storage preparationStorage() const noexcept { return _preparation.storage(); }
    // Per batchFrustumCulling invocation, not a frame number or a result index.
    // All borrows end inside this call, before any existing culling code is entered.
    static bool sample(const RenderScene &scene, bool reuse = false, CameraHandoff *capture = nullptr,
                       const Camera *view = nullptr) noexcept;
    // Independent camera queries only. An edit, a nested graph or a clear invalidates pending captures.
    static bool readyForCamera(const RenderScene &scene) noexcept;
    static uint64_t beginGraph() noexcept;
    static bool protectedGraph(uint64_t revision) noexcept;
    struct CameraCounts { uint64_t matched{}, rejected{}; };
    static CameraCounts cameraCounts() noexcept;
    static void recordComparison(bool matched) noexcept;
    static bool compare(const RenderScene &scene, CameraHandoff &capture, const Model *const *oldModels,
                        size_t count, const Model *skybox) noexcept;

    // No member of the original scene is needed to unwind after a failure.
    class Mutation final {
    public:
        Mutation(RenderScene &scene, Model *model, InstanceAction *action, bool adding) noexcept;
        Mutation(const Mutation &) = delete;
        Mutation &operator=(const Mutation &) = delete;
        ~Mutation() noexcept;
        void added(RenderScene &scene, Model *model) noexcept;
        void removing(RenderScene &scene, Model *model, size_t i) noexcept;
        void removed(RenderScene &scene) noexcept;
        void missed() noexcept;
    private:
        SceneInstances *_data{};
        InstanceAction *_action{};
        size_t _length{};
        size_t _position{};
        Kind _kind{Kind::Unknown};
        bool _armed{};
    };

private:
    friend class InstanceAction;
    friend class RenderScene;
    friend struct SceneInstancesTest;
    static void destroyForClear(Model *model);
    using Key = ScenePreparation::Key;
    static_assert(sizeof(Key) == 8 && sizeof(Kind) == 1);
    explicit SceneInstances(uint64_t lifetime) noexcept;
    static Kind classify(const InstanceBuild &build, Model *model) noexcept;
    bool revoke(Model *model, size_t i, const Registration *expected) noexcept;
    bool consistent(size_t count) const noexcept;
    bool verify(const RenderScene &scene, const InstanceTable::ReadTicket &ticket, uint32_t count) noexcept;
    const uint64_t _lifetime;
    uint64_t _tableId{};
    InstanceTable _table;
    ScenePreparation _preparation;
    std::vector<Key> _keys;
    std::vector<Kind> _kinds;
    Metrics _stats;
    bool _closed{};
};

// The trusted caller owns this object until the synchronous operation returns.
// A public remove, even for the same S and A, never receives this object.
class InstanceAction final {
public:
    enum class Intent : uint8_t { Attach, Detach, Rebind, Rebuild, Recycle, RecycleDetached };
    InstanceAction(RenderScene &scene, Model &model, Intent intent, const Registration &previous = {}) noexcept;
    InstanceAction(const InstanceAction &) = delete;
    InstanceAction &operator=(const InstanceAction &) = delete;
    ~InstanceAction() noexcept;
    bool live() const noexcept;
    void destroyModel(Model &model);
    void detach(RenderScene &scene, Model &model);
    void attach(RenderScene &scene, Model &model, const InstanceBuild &build);
    bool finish(bool success, Registration &result) noexcept;

private:
    friend class SceneInstances;
    friend class SceneInstances::Mutation;
    enum class Step : uint8_t { Destroy, Remove, Add, Busy, Finished, Closed };
    bool accept(const RenderScene &scene, const Model &model, Step step) const noexcept;
    void cancel() noexcept;
    RenderScene *_scene{};
    Model *_model{};
    uint64_t _lifetime{};
    uint64_t _serial{};
    Intent _intent;
    Step _step{Step::Closed};
    Registration _old;
    Registration _next;
    InstanceBuild _build;
    bool _pending{};
};
} // namespace scene
} // namespace cc
#endif

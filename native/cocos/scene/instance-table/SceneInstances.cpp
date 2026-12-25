#include "SceneInstances.h"
#if CC_USE_RENDER_INSTANCE_TABLE
#include <algorithm>
#include <limits>
#include <new>
#include <typeinfo>
#include "3d/assets/Mesh.h"
#include "scene/Model.h"
#include "scene/Octree.h"
#include "scene/RenderScene.h"
#include "scene/SubModel.h"

namespace cc::scene {
namespace {
// One engine thread, no registry of scene/model pointers. These guards exist
// only while a synchronous call is in progress.
uint64_t lastLifetime{};
uint64_t lastAction{};
InstanceAction *inFlight{};
bool editing{};

bool equalHandle(InstanceTable::Handle a, InstanceTable::Handle b) noexcept {
    return a.tableId == b.tableId && a.slot == b.slot && a.generation == b.generation;
}

template<class T>
bool reserveOne(std::vector<T> &items) {
    if (items.size() < items.capacity()) return true;
    const size_t limit = std::min<size_t>(items.max_size(), UINT32_MAX);
    if (items.size() >= limit) return false;
    items.reserve(items.size() + std::min(limit - items.size(), items.size() / 2 + 1));
    return true;
}
} // namespace

void SceneInstances::stop() noexcept {
    instanceTableStartup::stop(instanceTableStartup::Reason::SupportLost);
    if (inFlight) inFlight->cancel();
}

void SceneInstances::checkTree(bool enabled) noexcept {
    if (enabled && active()) stop();
}

const SceneInstances *SceneInstances::current(const RenderScene &scene) noexcept {
    if (!active()) return nullptr;
    const auto *state = scene._instances;
    return state && !state->_closed ? state : nullptr;
}

void SceneInstances::constructed(RenderScene &scene) noexcept {
    if (!active()) return;
    if (scene._instances || !scene._models.empty() || lastLifetime == UINT64_MAX || editing || inFlight) {
        stop();
        return;
    }
    scene._instances = new (std::nothrow) SceneInstances(++lastLifetime);
    if (!scene._instances || !scene._instances->_table.isUsable()) stop();
}

void SceneInstances::interrupt(const RenderScene *scene) noexcept {
    if (active() && (editing || (inFlight && (!scene || inFlight->_scene == scene)))) stop();
}

void SceneInstances::close(RenderScene &scene) noexcept {
    interrupt(&scene);
    auto *state = scene._instances;
    if (!state || state->_closed) return;
    state->_closed = true;
    state->_tableId = 0;
    if (!state->_table.close()) stop();
    std::vector<Key>().swap(state->_keys);
    std::vector<Kind>().swap(state->_kinds);
}

void SceneInstances::dispose(RenderScene &scene) noexcept {
    close(scene);
    delete scene._instances;
    scene._instances = nullptr;
}

void SceneInstances::destroyForClear(Model *model) {
    if (active()) {
        // An unknown override can run arbitrary code before reaching Model::destroy.
        // Never infer permission from the cleanup stack or the object address.
        if (typeid(*model) == typeid(Model)) {
            model->destroyImpl();
            return;
        }
        stop();
    }
    model->destroy();
}

SceneInstances::Kind SceneInstances::classify(const InstanceBuild &build, Model *model) noexcept {
    using Source = InstanceBuild::Source;
    if (!model || !build.lease || !build.build || build.model != model) return Kind::Unknown;
    switch (build.source) {
        case Source::DirectGeometry:
        case Source::Terrain:
        case Source::Particle:
        case Source::Skinned:
        case Source::UIMesh: return Kind::Excluded;
        case Source::MeshRenderer: break;
        default: return Kind::Unknown;
    }
    if (typeid(*model) != typeid(Model) || !model->isInited() || model->getType() != Model::Type::DEFAULT || !build.node ||
        model->getNode() != build.node || model->getTransform() != build.node) return Kind::Unknown;
    const auto &parts = model->getSubModels();
    const auto *mesh = build.mesh;
    if (!mesh) return parts.empty() ? Kind::EmptyNull : Kind::Unknown;
    const auto &info = mesh->getStruct();
    if (info.dynamic || info.morph) return Kind::Excluded;
    // getRenderingSubMeshes() may initialize the resource. Only observe the completed build.
    if (!mesh->_initialized || !mesh->_isMeshDataUploaded || mesh->_renderingSubMeshes.size() != parts.size()) return Kind::Unknown;
    // An upload can complete after skipping invalid primitives. A truncated
    // result is not evidence of a legitimate empty mesh or a complete build.
    if (info.primitives.size() != parts.size()) return Kind::Unknown;
    if (parts.empty()) return Kind::EmptyZero;
    for (size_t i = 0; i < parts.size(); ++i) {
        const auto *part = parts[i].get();
        if (!part || part->getOwner() != model || !part->getSubMesh() ||
            part->getSubMesh() != mesh->_renderingSubMeshes[i].get() || part->getSubMesh()->getMesh() != mesh ||
            !part->getSubMesh()->getSubMeshIdx() || *part->getSubMesh()->getSubMeshIdx() != i ||
            !part->getPasses() || part->getPasses()->empty()) return Kind::Unknown;
    }
    return Kind::Static;
}

bool SceneInstances::consistent(size_t count) const noexcept {
    return !_closed && _keys.size() == count && _kinds.size() == count && _table.isUsable() && !_table.isBusy();
}

SceneInstances::Kind SceneInstances::kind(size_t i) const noexcept {
    return active() && !_closed && i < _kinds.size() ? _kinds[i] : Kind::Unknown;
}

InstanceTable::Handle SceneInstances::handle(size_t i) const noexcept {
    if (kind(i) != Kind::Static || i >= _keys.size()) return {};
    return {_tableId, _keys[i].slot, _keys[i].generation};
}

bool SceneInstances::contains(InstanceTable::Handle h) const noexcept {
    return active() && !_closed && _table.contains(h);
}

SceneInstances::Metrics SceneInstances::metrics() const noexcept {
    auto result = _stats;
    result.columnsCapacity = _table.capacityBytes();
    result.activeBytes = 9ULL * _keys.size() + (sizeof(void *) + 49ULL) * (_stats.commits - _stats.revocations);
    result.indexCapacity = sizeof(Key) * _keys.capacity() + _kinds.capacity() + sizeof(_tableId);
    return result;
}

bool SceneInstances::verify(const RenderScene &scene, const InstanceTable::ReadTicket &ticket, uint32_t count) noexcept {
    // Traverse the old order independently. A handle must select the corresponding
    // owner even if the last dense row was moved to fill the gap.
    uint32_t matched = 0;
    const auto &models = scene.getModels();
    for (size_t i = 0; i < models.size(); ++i) {
        if (_kinds[i] != Kind::Static) {
            if (_keys[i].slot != UINT32_MAX || _keys[i].generation || _kinds[i] == Kind::Unknown ||
                _kinds[i] == Kind::Revoked) return false;
            continue;
        }
        InstanceTable::ReadRow copy;
        const Model *m = models[i].get();
        if (!m || !_table.readHandle(ticket, handle(i), copy) || copy.owner != m) return false;
        _stats.copied += sizeof(copy);
        const auto &data = copy.data;
        const auto *box = m->getWorldBounds();
        const auto *node = m->getNode();
        if ((data.state & InstanceTable::Initialized) == 0 ||
            bool(data.state & InstanceTable::HasNode) != (node != nullptr) ||
            bool(data.state & InstanceTable::HasBounds) != (box != nullptr) ||
            bool(data.state & InstanceTable::Enabled) != m->isEnabled() ||
            bool(data.state & InstanceTable::CastShadow) != m->isCastShadow() ||
            data.visFlags != static_cast<uint32_t>(m->getVisFlags()) ||
            data.layer != (node ? node->getLayer() : 0U)) return false;
        const auto &b = data.bounds;
        const Vec3 center = box ? box->getCenter() : Vec3::ZERO;
        const Vec3 half = box ? box->getHalfExtents() : Vec3::ZERO;
        if (b.centerX != center.x || b.centerY != center.y || b.centerZ != center.z ||
            b.halfX != half.x || b.halfY != half.y || b.halfZ != half.z) return false;
        ++matched;
    }
    return matched == count;
}

bool SceneInstances::sample(const RenderScene &scene, bool reuse) noexcept {
    if (!active()) return false;
    auto *state = scene._instances;
    if (!state || inFlight || editing || !state->consistent(scene.getModels().size()) ||
        (scene.getOctree() && scene.getOctree()->isEnabled())) {
        stop();
        return false;
    }
    auto &stats = state->_stats;
    ++stats.requests;
    if (reuse) return true;
    auto &table = state->_table;
    InstanceTable::Preparation work;
    auto failed = [&stats]() {
        ++stats.failures;
        stop();
        return false;
    };
    if (!table.beginPrepare(work)) return failed();
    for (uint32_t row = 0; row < work.rowCount(); ++row) {
        const auto *model = static_cast<const Model *>(table.nextOwner(work));
        if (!model) {
            (void)table.abortPrepare(work);
            return failed();
        }
        ++stats.inspected;
        InstanceTable::Data data{};
        if (const auto *bounds = model->getWorldBounds()) {
            const auto &c = bounds->center;
            const auto &h = bounds->halfExtents;
            data.bounds = {c.x, c.y, c.z, h.x, h.y, h.z};
            data.state |= InstanceTable::HasBounds;
        }
        if (const auto *node = model->getNode()) {
            data.state |= InstanceTable::HasNode;
            data.layer = node->getLayer();
        }
        if (model->isEnabled()) data.state |= InstanceTable::Enabled;
        if (model->isCastShadow()) data.state |= InstanceTable::CastShadow;
        data.visFlags = static_cast<uint32_t>(model->getVisFlags());
        const auto before = work.bytesWritten();
        if (!table.prepareRow(work, row, model, data)) return failed();
        stats.bytes += work.bytesWritten() - before;
        stats.changed += work.bytesWritten() != before;
    }
    const auto ticket = table.publishAndRead(work);
    if (!ticket.tableId) return failed();
    const bool valid = instanceTableStartup::status().state != instanceTableStartup::State::Verify ||
                       state->verify(scene, ticket, work.rowCount());
    if (!table.endRead(ticket) || !valid) return failed();
    ++stats.batches;
    return true;
}

bool SceneInstances::revoke(Model *model, size_t i, const Registration *expected) noexcept {
    const auto h = handle(i);
    if (expected && (expected->lifetime != _lifetime || !equalHandle(expected->handle, h))) return false;
    if (_kinds[i] == Kind::Static) {
        if (!_table.eraseIfOwner(h, model)) return false;
        ++_stats.revocations;
    } else if (_kinds[i] == Kind::Unknown || _kinds[i] == Kind::Revoked || _keys[i].generation != 0 || _keys[i].slot != UINT32_MAX) {
        return false;
    }
    _keys[i] = {};
    _kinds[i] = Kind::Revoked;
    return true;
}

SceneInstances::Mutation::Mutation(RenderScene &scene, Model *model, InstanceAction *action, bool adding) noexcept {
    if (!active()) return;
    auto *data = scene._instances;
    if (!data || editing || inFlight != action || !model || !data->consistent(scene._models.size()) ||
        (scene._octree && scene._octree->isEnabled()) || (adding && (!action || model->getScene()))) {
        stop();
        return;
    }
    if (action) {
        const auto required = adding ? InstanceAction::Step::Add : InstanceAction::Step::Remove;
        if (!action->accept(scene, *model, required)) {
            stop();
            return;
        }
        if (adding) {
            _kind = classify(action->_build, model);
            if (_kind == Kind::Unknown) {
                stop();
                return;
            }
        }
        action->_step = InstanceAction::Step::Busy;
    }
    editing = true;
    _armed = true;
    _length = scene._models.size();
    _data = data;
    _action = action;
}

SceneInstances::Mutation::~Mutation() noexcept {
    if (!_data) return;
    if (_armed) stop();
    editing = false;
}

void SceneInstances::Mutation::added(RenderScene &scene, Model *model) noexcept {
    if (!_armed || !active()) return;
    auto &state = *_data;
    if (_data != scene._instances || !_action || !state.consistent(_length) || scene._models.size() != _length + 1 ||
        scene._models.back().get() != model || model->getScene() != &scene) {
        stop();
        return;
    }
    InstanceTable::Handle h{};
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
    try {
#endif
        if (!reserveOne(state._keys) || !reserveOne(state._kinds)) {
            stop();
            return;
        }
        if (_kind == Kind::Static) {
            h = state._table.insert(model);
            if (!h.tableId || (state._tableId && h.tableId != state._tableId)) {
                stop();
                return;
            }
            ++state._stats.candidates;
        }
#if defined(__cpp_exceptions) || defined(_CPPUNWIND)
    } catch (...) {
        stop();
        return;
    }
#endif
    state._keys.push_back({h.slot, h.generation});
    state._kinds.push_back(_kind);
    if (h.tableId) {
        state._tableId = h.tableId;
        ++state._stats.commits;
    }
    _action->_next = {state._lifetime, _action->_build.lease, _action->_build.build, h};
    _action->_step = InstanceAction::Step::Finished;
    _armed = false;
}

void SceneInstances::Mutation::removing(RenderScene &scene, Model *model, size_t i) noexcept {
    if (!_armed || !active()) return;
    if (_data != scene._instances || !_data->consistent(_length) || _length != scene._models.size() ||
        i >= _length || scene._models[i].get() != model || model->getScene() != &scene) {
        stop();
        return;
    }
    if (_action && _action->_pending) {
        if (_data->_kinds[i] != Kind::Revoked || _data->_keys[i].generation != 0 ||
            _action->_old.lifetime != _data->_lifetime) {
            stop();
            return;
        }
        _action->_pending = false;
    } else if (!_data->revoke(model, i, _action ? &_action->_old : nullptr)) {
        stop();
        return;
    }
    _position = i;
}

void SceneInstances::Mutation::removed(RenderScene &scene) noexcept {
    if (!_armed || !active()) return;
    // erase may have released the last Model reference. Use only the saved position.
    if (_data != scene._instances || !_data->consistent(_length) || scene._models.size() + 1 != _length) {
        stop();
        return;
    }
    _data->_keys.erase(_data->_keys.begin() + _position);
    _data->_kinds.erase(_data->_kinds.begin() + _position);
    _data->_stats.shifts += 9ULL * (_length - _position - 1);
    if (_action) {
        using Step = InstanceAction::Step;
        _action->_step = _action->_intent == InstanceAction::Intent::Detach ? Step::Finished :
                         _action->_intent == InstanceAction::Intent::Recycle ? Step::Destroy : Step::Add;
    }
    _armed = false;
}

void SceneInstances::Mutation::missed() noexcept {
    if (_armed && _action) stop();
    _armed = false;
}

InstanceAction::InstanceAction(RenderScene &scene, Model &model, Intent intent, const Registration &previous) noexcept
: _intent(intent), _old(previous) {
    if (!SceneInstances::active()) return;
    auto *state = scene._instances;
    const auto &models = scene.getModels();
    const bool detached = intent == Intent::RecycleDetached;
    const bool needsOwner = intent != Intent::Attach && !detached;
    if (!state || !state->consistent(models.size()) || editing || inFlight || lastAction == UINT64_MAX ||
        model.getScene() != (needsOwner ? &scene : nullptr) ||
        (intent != Intent::Attach && (previous.lifetime != state->lifetime() || !previous.lease || !previous.build)) ||
        (detached && previous.handle.tableId)) {
        SceneInstances::stop();
        return;
    }
    if (intent == Intent::Rebuild || intent == Intent::Recycle) {
        // A newly constructed MeshRenderer normally replaces the last, empty model.
        // Only use this hint before any callback. The original remove still does its own find.
        size_t i = models.size();
        if (i) {
            ++state->_stats.additionalComparisons;
            --i;
            if (models[i].get() != &model) {
                const auto it = std::find(models.begin(), models.end() - 1, &model);
                const auto offset = static_cast<size_t>(it - models.begin());
                state->_stats.additionalComparisons += offset + (offset < i);
                i = (offset < i) ? offset : models.size();
            }
        }
        if (i == models.size() || !state->revoke(&model, i, &previous)) {
            SceneInstances::stop();
            return;
        }
        _pending = true;
    }
    _scene = &scene;
    _model = &model;
    _lifetime = state->lifetime();
    _serial = ++lastAction;
    _step = intent == Intent::Attach ? Step::Add : (intent == Intent::Rebuild || detached) ? Step::Destroy : Step::Remove;
    inFlight = this;
}

InstanceAction::~InstanceAction() noexcept {
    if (inFlight == this) SceneInstances::stop();
}

void InstanceAction::cancel() noexcept {
    _step = Step::Closed;
    _pending = false;
    _scene = nullptr;
    _model = nullptr;
    if (inFlight == this) inFlight = nullptr;
}

bool InstanceAction::live() const noexcept {
    return SceneInstances::active() && inFlight == this && _serial && _step != Step::Closed;
}

bool InstanceAction::accept(const RenderScene &scene, const Model &model, Step step) const noexcept {
    return live() && _step == step && _model == &model && _scene == &scene &&
           scene._instances && scene._instances->lifetime() == _lifetime;
}

void InstanceAction::destroyModel(Model &model) {
    if (!live() || _model != &model || _step != Step::Destroy) {
        SceneInstances::stop();
        model.destroy();
        return;
    }
    _step = Step::Busy;
    SceneInstances::destroyForClear(&model);
    if (live()) _step = (_intent == Intent::Recycle || _intent == Intent::RecycleDetached) ? Step::Finished : Step::Remove;
}

void InstanceAction::detach(RenderScene &scene, Model &model) {
    scene.removeModelImpl(&model, this);
}

void InstanceAction::attach(RenderScene &scene, Model &model, const InstanceBuild &build) {
    if (live() && _intent != Intent::Attach && (build.lease != _old.lease ||
        (_intent == Intent::Rebuild ? build.build <= _old.build : build.build != _old.build))) SceneInstances::stop();
    _build = build;
    scene.addModelImpl(&model, this);
}

bool InstanceAction::finish(bool success, Registration &result) noexcept {
    if (!live()) return false;
    if (!success || _pending || _step != Step::Finished) {
        SceneInstances::stop();
        return false;
    }
    result = _next;
    cancel();
    return true;
}
} // namespace cc::scene
#endif

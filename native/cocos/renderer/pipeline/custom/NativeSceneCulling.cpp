#include "cocos/renderer/pipeline/Define.h"
#include "cocos/renderer/pipeline/PipelineSceneData.h"
#include "cocos/renderer/pipeline/custom/LayoutGraphUtils.h"
#include "cocos/renderer/pipeline/custom/NativeBuiltinUtils.h"
#include "cocos/renderer/pipeline/custom/NativePipelineTypes.h"
#include "cocos/renderer/pipeline/custom/RenderGraphTypes.h"
#include "render-baseline/BaselineRecorder.h"
#include "cocos/renderer/pipeline/custom/details/GslUtils.h"
#include "cocos/scene/DirectionalLight.h"
#include "cocos/scene/Octree.h"
#include "cocos/scene/PointLight.h"
#include "cocos/scene/RangedDirectionalLight.h"
#include "cocos/scene/ReflectionProbe.h"
#include "cocos/scene/RenderScene.h"
#include "scene/instance-table/SceneInstances.h"
#if CC_USE_RENDER_INSTANCE_TABLE
#include "scene/instance-table/CameraAdmission.h"
#include "scene/instance-table/CameraHandoff.h"
#include <cstdio>
#endif
#include "cocos/scene/Skybox.h"
#include "cocos/scene/SphereLight.h"
#include "cocos/scene/SpotLight.h"
#if CC_USE_RENDER_INSTANCE_TABLE
#include "ClientCameraSource.h"
#if CC_S3_DIRECT_CLIENT && defined(OPAQUE)
#undef OPAQUE
#endif
#endif

#include <boost/align/align_up.hpp>

namespace cc {

namespace render {

const static uint32_t REFLECTION_PROBE_DEFAULT_MASK =
    ~static_cast<uint32_t>(pipeline::LayerList::UI_2D) &
    ~static_cast<uint32_t>(pipeline::LayerList::PROFILER) &
    ~static_cast<uint32_t>(pipeline::LayerList::UI_3D) &
    ~static_cast<uint32_t>(pipeline::LayerList::GIZMOS) &
    ~static_cast<uint32_t>(pipeline::LayerList::SCENE_GIZMO) &
    ~static_cast<uint32_t>(pipeline::LayerList::EDITOR);

void NativeRenderQueue::clear() noexcept {
    probeQueue.clear();
    opaqueQueue.instances.clear();
    transparentQueue.instances.clear();
    opaqueInstancingQueue.clear();
    transparentInstancingQueue.clear();
    camera = nullptr;
    sceneFlags = SceneFlags::NONE;
    lightByteOffset = 0xFFFFFFFF;
}

bool NativeRenderQueue::empty() const noexcept {
    return opaqueQueue.instances.empty() &&
           transparentQueue.instances.empty() &&
           opaqueInstancingQueue.empty() &&
           transparentInstancingQueue.empty();
}

FrustumCullingID SceneCulling::getOrCreateFrustumCulling(const SceneData& sceneData) {
    const auto* const scene = sceneData.scene;
    // get or add scene to queries
    auto& queries = frustumCullings[scene];

    // check cast shadow
    const bool bCastShadow = any(sceneData.flags & SceneFlags::SHADOW_CASTER);
    const bool bProbePass = any(sceneData.flags & SceneFlags::REFLECTION_PROBE);

    // get or create query source
    // make query key
    const auto key = FrustumCullingKey{
        sceneData.camera,
        sceneData.light.probe,
        sceneData.light.light,
        sceneData.light.level,
        bCastShadow,
        bProbePass,
    };

    // find query source
    auto iter = queries.resultIndex.find(key);
    if (iter == queries.resultIndex.end()) {
        // create query source
        // make query source id
        const FrustumCullingID frustomCulledResultID{numFrustumCulling++};
        if (numFrustumCulling > frustumCullingResults.size()) {
            // space is not enough, create query source
            CC_EXPECTS(numFrustumCulling == frustumCullingResults.size() + 1);
            frustumCullingResults.emplace_back();
        }
        // add query source to query index
        bool added = false;
        std::tie(iter, added) = queries.resultIndex.emplace(key, frustomCulledResultID);
        CC_ENSURES(added);
    }
    return iter->second;
}

LightBoundsCullingID SceneCulling::getOrCreateLightBoundsCulling(
    const SceneData& sceneData, FrustumCullingID frustumCullingID) {
    if (!any(sceneData.cullingFlags & CullingFlags::LIGHT_BOUNDS)) {
        return {};
    }
    if (sceneData.shadingLight->getType() == scene::LightType::DIRECTIONAL) {
        return {};
    }
    if (!enableLightCulling) {
        return {};
    }

    CC_EXPECTS(sceneData.shadingLight);
    const auto* const scene = sceneData.scene;
    CC_EXPECTS(scene);

    auto& queries = lightBoundsCullings[scene];

    // get or create query source
    // make query key
    const auto key = LightBoundsCullingKey{
        frustumCullingID,
        sceneData.camera,
        sceneData.light.probe,
        sceneData.shadingLight,
    };

    // find query source
    auto iter = queries.resultIndex.find(key);
    if (iter == queries.resultIndex.end()) {
        // create query source
        // make query source id
        const LightBoundsCullingID lightBoundsCullingID{numLightBoundsCulling++};
        if (numLightBoundsCulling > lightBoundsCullingResults.size()) {
            // space is not enough, create query source
            CC_EXPECTS(numLightBoundsCulling == lightBoundsCullingResults.size() + 1);
            lightBoundsCullingResults.emplace_back();
        }
        // add query source to query index
        bool added = false;
        std::tie(iter, added) = queries.resultIndex.emplace(key, lightBoundsCullingID);
        CC_ENSURES(added);
    }
    return iter->second;
}

NativeRenderQueueID SceneCulling::getOrCreateRenderQueue(
    const NativeRenderQueueKey& renderQueueKey, SceneFlags sceneFlags, const scene::Camera* camera) {
    constexpr auto categoryMask = SceneFlags::SHADOW_CASTER | SceneFlags::REFLECTION_PROBE;
    constexpr auto drawMask = SceneFlags::OPAQUE | SceneFlags::MASK | SceneFlags::BLEND;
    constexpr auto allMask = categoryMask | drawMask;

    auto iter = renderQueueIndex.find(renderQueueKey);
    if (iter != renderQueueIndex.end()) {
        auto& rq = renderQueues[iter->second.value];
        CC_EXPECTS(rq.camera == camera);
        CC_EXPECTS((sceneFlags & categoryMask) == (rq.sceneFlags & categoryMask));
        // merge scene flags
        rq.sceneFlags |= sceneFlags & drawMask;
        return iter->second;
    }

    const auto targetID = numRenderQueues++;

    // renderQueues are not cleared, so we can reuse the space
    // this->renderQueues.size() is more like a capacity
    if (numRenderQueues > renderQueues.size()) {
        CC_EXPECTS(numRenderQueues == renderQueues.size() + 1);
        renderQueues.emplace_back();
    }

    // Update render queue index
    auto res = renderQueueIndex.emplace(renderQueueKey, NativeRenderQueueID{targetID});
    CC_ENSURES(res.second);

    CC_ENSURES(targetID < renderQueues.size());
    auto& rq = renderQueues[targetID];
    CC_EXPECTS(rq.empty());
    CC_EXPECTS(rq.camera == nullptr);
    CC_EXPECTS(rq.sceneFlags == SceneFlags::NONE);

    rq.camera = camera;
    rq.sceneFlags = sceneFlags & allMask;
    return NativeRenderQueueID{targetID};
}

void SceneCulling::collectCullingQueries(const RenderGraph& rg) {
    for (const auto vertID : rg.vertices()) {
        if (!rg.holds<Scene_>(vertID)) {
            continue;
        }
        const auto& sceneData = rg.value(Scene_{}, vertID);
        if (!sceneData.scene) {
            CC_EXPECTS(false);
            continue;
        }
        const auto frustomCulledResultID = getOrCreateFrustumCulling(sceneData);
        render::baseline::requestQuery(frustomCulledResultID.value);
        const auto lightBoundsCullingID = getOrCreateLightBoundsCulling(sceneData, frustomCulledResultID);

        // Get render queue phaseLayoutID
        const auto queueID = rg.get_parent(vertID);
        CC_ENSURES(queueID != RenderGraph::null_vertex());
        CC_EXPECTS(rg.holds<Queue_>(queueID));
        const auto& renderQueue = rg.value(Queue_{}, queueID);
        const auto phaseLayoutID = renderQueue.phaseID;
        CC_EXPECTS(phaseLayoutID != LayoutGraphData::null_vertex());

        // Make render queue key
        NativeRenderQueueKey renderQueueKey{
            frustomCulledResultID,
            lightBoundsCullingID,
            phaseLayoutID,
        };

        // Get or create render queue
        const auto renderQueueID = getOrCreateRenderQueue(renderQueueKey, sceneData.flags, sceneData.camera);

        // add render queue query
        auto res = renderQueueQueryIndex.emplace(
            vertID,
            NativeRenderQueueQuery{
                frustomCulledResultID,
                lightBoundsCullingID,
                renderQueueID});
        CC_ENSURES(res.second);
    }
}

namespace {

const pipeline::PipelineSceneData* kPipelineSceneData = nullptr;

const LayoutGraphData* kLayoutGraph = nullptr;

bool isNodeVisible(const Node* node, uint32_t visibility) {
    return node && ((visibility & node->getLayer()) == node->getLayer());
}

uint32_t isModelVisible(const scene::Model& model, uint32_t visibility) {
    return visibility & static_cast<uint32_t>(model.getVisFlags());
}

uint32_t isVisible(const scene::Model& model, uint32_t visibility) {
    return isNodeVisible(model.getNode(), visibility) || isModelVisible(model, visibility);
}

bool isReflectProbeMask(const scene::Model& model) {
    return ((model.getNode()->getLayer() & REFLECTION_PROBE_DEFAULT_MASK) == model.getNode()->getLayer()) ||
           (REFLECTION_PROBE_DEFAULT_MASK & static_cast<uint32_t>(model.getVisFlags()));
}

bool isIntersectAABB(const geometry::AABB& lAABB, const geometry::AABB& rAABB) {
    return !lAABB.aabbAabb(rAABB);
}

bool isFrustumCulled(const scene::Model& model, const geometry::Frustum& frustum, bool castShadow) {
    const auto* const modelWorldBounds = model.getWorldBounds();
    if (!modelWorldBounds) {
        return false;
    }
    geometry::AABB transWorldBounds{};
    transWorldBounds.set(modelWorldBounds->getCenter(), modelWorldBounds->getHalfExtents());
    const scene::Shadows& shadows = *kPipelineSceneData->getShadows();
    if (shadows.getType() == scene::ShadowType::PLANAR && castShadow) {
        modelWorldBounds->transform(shadows.getMatLight(), &transWorldBounds);
    }
    return !transWorldBounds.aabbFrustum(frustum);
}

void octreeCulling(
    const scene::Octree& octree,
    const scene::Model* skyboxModel,
    const scene::RenderScene& scene,
    const scene::Camera& camera,
    const geometry::Frustum& cameraOrLightFrustum,
    bool bCastShadow,
    ccstd::vector<const scene::Model*>& models) {
    const auto visibility = camera.getVisibility();
    const auto camSkyboxFlag = (static_cast<int32_t>(camera.getClearFlag()) & scene::Camera::SKYBOX_FLAG);
    if (!bCastShadow && skyboxModel && camSkyboxFlag) {
        models.emplace_back(skyboxModel);
    }
    // add instances without world bounds
    for (const auto& pModel : scene.getModels()) {
        CC_EXPECTS(pModel);
        const auto& model = *pModel;
        if (!model.isEnabled() || !model.getNode() || model.getWorldBounds() || (bCastShadow && !model.isCastShadow())) {
            continue;
        }
        // filter model by view visibility
        if (isNodeVisible(model.getNode(), visibility) || isModelVisible(model, visibility)) {
            models.emplace_back(&model);
        }
    }
    // add instances with world bounds
    octree.queryVisibility(&camera, cameraOrLightFrustum, bCastShadow, models);

    // TODO(zhouzhenglong): move lod culling into octree query
    auto iter = std::remove_if(
        models.begin(), models.end(),
        [&](const scene::Model* model) {
            return scene.isCulledByLod(&camera, model);
        });
    models.erase(iter, models.end());
}

#if CC_USE_RENDER_INSTANCE_TABLE
void sceneCulling(const scene::Model *, const scene::RenderScene &, const scene::Camera &,
                  const geometry::Frustum &, bool, bool, const scene::ReflectionProbe *,
                  ccstd::vector<const scene::Model *> &, struct CameraQuery *);

// Indexed by the current graph's result IDs only. No state in generated types.
struct CameraQuery {
    scene::CameraHandoff capture;
    const scene::RenderScene *source{};
    const scene::RenderScene *cameraScene{};
    FrustumCullingKey key{};
    const scene::Model *skybox{};
    uint32_t visibility{};
    int32_t skyFlag{};
    float planes[6][4]{};
    bool unsupported{};
    bool projected{};
    bool checked{};
    bool matched{};
#if CC_USE_RENDER_BASELINE
    // S1 "both" only. These are diagnostic subsets of CullTotal.
    uint64_t sampleNs{}, resolveNs{};
#endif

    bool sample(const scene::RenderScene &scene, const scene::Model *sky = nullptr) noexcept {
        bind(scene, sky, key.camera->getFrustum(), key.camera->getVisibility(),
             static_cast<int32_t>(key.camera->getClearFlag()) & scene::Camera::SKYBOX_FLAG);
#if CC_USE_RENDER_BASELINE
        const auto start = baseline::isCorrectnessEnabled() ? baseline::timeStart() : 0;
#endif
        const bool valid = scene::SceneInstances::sample(scene, false, &capture, key.camera);
#if CC_USE_RENDER_BASELINE
        if (start) sampleNs = baseline::timeStart() - start;
#endif
        return valid;
    }

    // The visitor proved the owner for every position. Only value identities
    // and the static visibility bit crossed endRead. Merge in list order,
    // independently of the legacy filter, without publishing any pointers.
    void project() noexcept {
        if (!capture.published() || !sameView(*key.camera) ||
            capture.size() != source->getModels().size()) return;
        if (skybox && skyFlag) capture.sky();
        for (uint32_t i = 0; i != capture.size(); ++i) {
            const auto &item = capture.entry(i);
            const auto &model = *source->getModels()[i];
            if (item.kind == scene::CameraHandoff::Kind::Static) {
                if (!item.inFrustum) continue;
            } else if (!model.isEnabled() || !model.getNode() || !isVisible(model, visibility) ||
                       isFrustumCulled(model, key.camera->getFrustum(), false)) {
                continue;
            }
            if (!source->isCulledByLod(key.camera, &model)) capture.accept(i);
        }
        projected = capture.published();
    }

    void bind(const scene::RenderScene &scene,
              const scene::Model *sky, const geometry::Frustum &frustum,
              uint32_t mask, int32_t flag) noexcept {
        source = &scene;
        cameraScene = key.camera->getScene();
        skybox = sky;
        visibility = mask;
        skyFlag = flag;
        for (size_t i = 0; i < frustum.planes.size(); ++i) {
            const auto &plane = *frustum.planes[i];
            planes[i][0] = plane.n.x;
            planes[i][1] = plane.n.y;
            planes[i][2] = plane.n.z;
            planes[i][3] = plane.d;
        }
    }

    bool sameView(const scene::Camera &camera) const noexcept {
        if (&camera != key.camera || camera.getScene() != cameraScene || (cameraScene && cameraScene != source) ||
            visibility != camera.getVisibility() ||
            skyFlag != (static_cast<int32_t>(camera.getClearFlag()) & scene::Camera::SKYBOX_FLAG)) return false;
        const auto &frustum = camera.getFrustum();
        for (size_t i = 0; i < frustum.planes.size(); ++i) {
            const auto &plane = *frustum.planes[i];
            if (planes[i][0] != plane.n.x || planes[i][1] != plane.n.y ||
                planes[i][2] != plane.n.z || planes[i][3] != plane.d) return false;
        }
        return true;
    }
};

struct CameraBatch {
    std::unique_ptr<CameraQuery[]> queries;
    uint64_t fence{};
    uint64_t revision{};
    uint32_t count{};
    const RenderGraph *graph{};
    CameraDispatch *report{};
    bool single{};
    bool finalized{};

    void reject(CameraDispatch::Reason reason) const noexcept {
        if (!single) scene::SceneInstances::recordComparison(false);
        if (report) {
            ++report->rejected;
            report->reason = reason;
        }
    }

    void begin(size_t size) noexcept {
        revision = scene::SceneInstances::beginGraph();
        if (!revision || !size || size > UINT32_MAX || size > PTRDIFF_MAX / sizeof(CameraQuery)) return;
        queries.reset(new (std::nothrow) CameraQuery[size]);
        if (queries) count = static_cast<uint32_t>(size);
        else reject(CameraDispatch::Reason::Storage);
    }

    void checkConsumers(const SceneCulling &ctx) {
        for (const auto &[scene, lights] : ctx.lightBoundsCullings) {
            for (const auto &[key, target] : lights.resultIndex) {
                const auto id = key.frustumCullingID.value;
                if (id < count) queries[id].unsupported = true; // unsupported even if later pruned
            }
        }
        for (const auto &[key, target] : ctx.renderQueueIndex) {
            const auto id = key.frustumCulledResultID.value;
            if (id >= count) continue;
            auto &query = queries[id];
            if (!query.source) continue;
            if (key.lightBoundsCulledResultID.value != UINT32_MAX ||
                target.value >= ctx.numRenderQueues || target.value >= ctx.renderQueues.size() ||
                ctx.renderQueues[target.value].camera != query.key.camera) {
                query.unsupported = true;
            }
            query.checked = true;
        }
        for (const auto &[vertex, desc] : ctx.renderQueueQueryIndex) {
            const auto id = desc.frustumCulledResultID.value;
            if (id >= count || !queries[id].source) continue;
            auto &query = queries[id];
            if (desc.lightBoundsCulledResultID.value != UINT32_MAX ||
                desc.renderQueueTarget.value >= ctx.numRenderQueues ||
                desc.renderQueueTarget.value >= ctx.renderQueues.size() ||
                ctx.renderQueues[desc.renderQueueTarget.value].camera != query.key.camera) {
                query.unsupported = true;
            }
            if (graph) {
                const auto parent = graph->get_parent(vertex);
                const auto &data = graph->value(Scene_{}, vertex);
#if CC_S3_DIRECT_CLIENT
                // A non-default phase (e.g. forward-add) shares the whole
                // frustum result. Leave that result on the ordinary path.
                if (graph->getLayout(parent) != "default" ||
                    (data.shadingLight && (data.shadingLight.get() != query.source->getMainLight() ||
                                           data.shadingLight->getType() != scene::LightType::DIRECTIONAL))) {
                    query.unsupported = true;
                }
#endif
                const NativeRenderQueueKey key{desc.frustumCulledResultID, desc.lightBoundsCulledResultID,
                                               graph->value(Queue_{}, parent).phaseID};
                const auto target = ctx.renderQueueIndex.find(key);
                if (data.scene != query.source || data.camera != query.key.camera ||
                    target == ctx.renderQueueIndex.end() || target->second.value != desc.renderQueueTarget.value) {
                    query.unsupported = true;
                }
            }
        }
    }

#if CC_S3_DIRECT_CLIENT
    void classify(const SceneCulling &ctx) {
        if (!count) return;
        // Use the same associations as final resolution, before deciding
        // whether to omit any legacy scan. No camera fields are read here.
        for (const auto &[scene, group] : ctx.frustumCullings) {
            for (const auto &[key, result] : group.resultIndex) {
                if (result.value >= count) continue;
                auto &query = queries[result.value];
                query.source = scene;
                query.key = key;
            }
        }
        checkConsumers(ctx);
        for (uint32_t id = 0; id < count; ++id) {
            auto &query = queries[id];
            query.unsupported |= !query.checked;
            query.source = nullptr; // only a successful sample can publish
        }
    }
#endif

    // No light, queue or pass has consumed a list yet. Resolve once per
    // result, after validating every target, before any dependent work.
    void preflight(SceneCulling &ctx) {
        if (finalized) return;
        if (!count) {
            CameraAdmission::closeSelection(ctx); // Maintain or no batch storage
            return;
        }
        if (!CameraAdmission::intact(ctx)) return;
        finalized = true;
#if CC_USE_RENDER_BASELINE
        const bool trace = baseline::isCorrectnessEnabled();
        const auto start = trace ? baseline::timeStart() : 0;
#endif
#if !CC_S3_DIRECT_CLIENT
        checkConsumers(ctx);
#endif
        for (uint32_t id = 0; id < count; ++id) {
            auto &query = queries[id];
            if (!query.source || !query.checked || query.unsupported) continue;
            if (!CameraAdmission::intact(ctx)) return;
            if (!query.projected || !scene::SceneInstances::protectedGraph(revision) ||
                (single && (!report || !CameraAdmission::authorized(ctx))) ||
                id >= ctx.numFrustumCulling || id >= ctx.frustumCullingResults.size() ||
                !query.key.camera || query.key.probe || query.key.light ||
                query.key.castShadow || query.key.probePass) continue;
            const auto found = ctx.frustumCullings.find(query.source);
            if (found == ctx.frustumCullings.end()) continue;
            const auto &index = found->second.resultIndex;
            const auto result = index.find(query.key);
            if (result == index.end() || result->second.value != id || !query.sameView(*query.key.camera)) continue;
            auto &models = ctx.frustumCullingResults[id];
#if CC_USE_RENDER_BASELINE
            const auto resolveStart = start ? baseline::timeStart() : 0;
#endif
            // The result slot is private scratch until the entire list
            // (including hidden identities) passes the independent recheck.
            if (single) {
                const auto &owners = query.source->getModels();
                if (!models.empty() || owners.size() != query.capture.size()) continue;
                if (query.skybox && query.skyFlag) models.emplace_back(query.skybox);
                for (uint32_t i = 0; i != query.capture.size(); ++i) {
                    if (query.capture.entry(i).visible) models.emplace_back(owners[i].get());
                }
            }
            query.matched = scene::SceneInstances::compare(*query.source, query.capture,
                                                            models.data(), models.size(), query.skybox);
#if CC_USE_RENDER_BASELINE
            if (resolveStart) query.resolveNs = baseline::timeStart() - resolveStart;
#endif
        }
#if CC_USE_RENDER_BASELINE
        if (start) {
            const auto elapsed = baseline::timeStart() - start;
            uint64_t bytes = uint64_t(count) * sizeof(CameraQuery);
            for (uint32_t i = 0; i < count; ++i) bytes += queries[i].capture.bytes();
            std::fprintf(stderr, "S3 preflight %llu ns=%llu scratch=%llu\n",
                         static_cast<unsigned long long>(fence), static_cast<unsigned long long>(elapsed),
                         static_cast<unsigned long long>(bytes));
        }
#endif
        if (!CameraAdmission::closeSelection(ctx)) return;
        for (uint32_t id = 0; id < count; ++id) {
            auto &query = queries[id];
            if (!query.source || (!query.checked && !single)) continue;
            if (!CameraAdmission::intact(ctx)) return;
            if (single) {
                // An earlier comparison may have succeeded before a later
                // query revoked this invocation. Nothing has consumed it yet.
                const bool authorized = CameraAdmission::authorized(ctx);
                query.matched = query.matched && authorized;
                auto &models = ctx.frustumCullingResults.at(id);
                if (!query.matched) {
                    // A local identity mismatch invalidates this list, not
                    // the owner graph. Verify the actual consumers below.
                    // Only the direct client has a per-consumer check.
                    if (!CameraAdmission::intact(ctx, !CC_S3_DIRECT_CLIENT || !authorized)) return;
                    reject(!authorized ? CameraDispatch::Reason::Interrupted :
                           query.capture.firstMismatch() != UINT32_MAX ? CameraDispatch::Reason::Identity :
                                                                        CameraDispatch::Reason::InvalidQuery);
                    models.clear();
                    const auto &camera = *query.key.camera;
                    sceneCulling(query.skybox, *query.source, camera, camera.getFrustum(),
                                 false, false, nullptr, models, nullptr);
                    ++report->oldScans;
                    if (report->aborted) return; // do not trace a revoked legacy list
                } else {
                    ++report->selected;
                }
                baseline::recordQuery(id, models.data(), static_cast<uint32_t>(models.size()),
                                      static_cast<uint32_t>(query.source->getModels().size()),
                                      query.key.camera, nullptr, query.key.lightLevel, false, nullptr);
            } else {
                if (report) ++report->compared;
                if (query.matched) scene::SceneInstances::recordComparison(true);
                else reject(CameraDispatch::Reason::InvalidQuery);
            }
#if CC_USE_RENDER_BASELINE
            // Join the S1 model, queue, pass and draw traces by graph and
            // result. A separate source tag distinguishes sky from specials.
            if (trace) {
                if (start) {
                    std::fprintf(stderr, "S3 cost %llu %u sampleNs=%llu resolveNs=%llu entriesB=%llu\n",
                                 static_cast<unsigned long long>(fence), id,
                                 static_cast<unsigned long long>(query.sampleNs),
                                 static_cast<unsigned long long>(query.resolveNs),
                                 static_cast<unsigned long long>(query.capture.bytes()));
                }
                std::fprintf(stderr, "S3 query %llu %u match=%u first=%u submit=%s\n",
                             static_cast<unsigned long long>(fence), id, unsigned(query.matched), query.capture.firstMismatch(),
                             single && query.matched ? "candidate" : "old");
                if (!query.matched) continue;
                query.capture.ordered([&](uint64_t life, uint32_t pos, scene::SceneInstances::Kind kind,
                                          uint64_t table, uint64_t token) noexcept {
                    std::fprintf(stderr, "S3 id %llu %u %llu %u %u %llu %llu\n",
                                 static_cast<unsigned long long>(fence), id, static_cast<unsigned long long>(life),
                                 pos, unsigned(kind), static_cast<unsigned long long>(table), static_cast<unsigned long long>(token));
                });
            }
#endif
        }
        // The original queue loop below is the sole submitter, even on success.
        // Release everything before any Pass or probe code can call out.
        queries.reset();
        count = 0;
    }
};
#endif

void bruteForceCulling(
    const scene::Model* skyboxModel,
    const scene::RenderScene& scene,
    const scene::Camera& camera,
    const geometry::Frustum& cameraOrLightFrustum,
    bool bCastShadow,
    bool bProbePass,
    const scene::ReflectionProbe* probe,
    ccstd::vector<const scene::Model*>& models) {
    const auto visibility = camera.getVisibility();
    const auto camSkyboxFlag = (static_cast<int32_t>(camera.getClearFlag()) & scene::Camera::SKYBOX_FLAG);
    if (!bCastShadow && skyboxModel && camSkyboxFlag) {
        models.emplace_back(skyboxModel);
    }
    const auto &oldOrder = scene.getModels();
    for (const auto& pModel : oldOrder) {
        CC_EXPECTS(pModel);
        const auto& model = *pModel;
        if (!model.isEnabled() || !model.getNode() || (bCastShadow && !model.isCastShadow())) {
            continue;
        }
        // lod culling
        if (scene.isCulledByLod(&camera, &model)) {
            continue;
        }
        if (!bProbePass || (probe && probe->getProbeType() == cc::scene::ReflectionProbe::ProbeType::CUBE)) {
            // filter model by view visibility
            if (isNodeVisible(model.getNode(), visibility) || isModelVisible(model, visibility)) {
                const auto* const wBounds = model.getWorldBounds();
                // frustum culling
                if (wBounds && ((!probe && isFrustumCulled(model, cameraOrLightFrustum, bCastShadow)) ||
                                (probe && isIntersectAABB(*wBounds, *probe->getBoundingBox())))) {
                    continue;
                }

                models.emplace_back(&model);
            }
        } else if (isReflectProbeMask(model)) {
            models.emplace_back(&model);
        }
    }
}

void sceneCulling(
    const scene::Model* skyboxModel,
    const scene::RenderScene& scene,
    const scene::Camera& camera,
    const geometry::Frustum& cameraOrLightFrustum,
    bool bCastShadow,
    bool bProbePass,
    const scene::ReflectionProbe* probe,
    ccstd::vector<const scene::Model*>& models
#if CC_USE_RENDER_INSTANCE_TABLE
    , CameraQuery *query = nullptr
#endif
    ) {
    CC_EXPECTS(bProbePass || !probe);
    const auto* const octree = scene.getOctree();
    if (octree && octree->isEnabled() && !probe) {
        octreeCulling(
            *octree, skyboxModel,
            scene, camera, cameraOrLightFrustum, bCastShadow, models);
    } else {
#if CC_USE_RENDER_INSTANCE_TABLE
        if (query) query->project();
#endif
        bruteForceCulling(
            skyboxModel,
            scene, camera, cameraOrLightFrustum, bCastShadow, bProbePass, probe, models);
    }
}

} // namespace

#if CC_USE_RENDER_INSTANCE_TABLE
static void runFrustumQueries(SceneCulling &ctx, const NativePipeline &ppl, CameraBatch *batch) {
    const auto &frustumCullings = ctx.frustumCullings;
    auto &frustumCullingResults = ctx.frustumCullingResults;
    // The dispatch outlives this loop, including fallback without a capture batch.
    const auto *const dispatch = CameraAdmission::report(ctx);
#else
void SceneCulling::batchFrustumCulling(const NativePipeline& ppl) {
#endif
    const auto& pplSceneData = *ppl.getPipelineSceneData();
    const auto* const skybox = pplSceneData.getSkybox();
    const auto* const skyboxModel = skybox && skybox->isEnabled() ? skybox->getModel() : nullptr;

    for (const auto& [scene, queries] : frustumCullings) {
        CC_ENSURES(scene);
#if CC_USE_RENDER_INSTANCE_TABLE
        bool sampled = false;
#endif
        for (const auto& [key, frustomCulledResultID] : queries.resultIndex) {
#if CC_USE_RENDER_INSTANCE_TABLE
            // A previous scan may have lost its inputs. Stop before even reading the camera.
            if (dispatch && dispatch->aborted) return;
#endif
            CC_EXPECTS(key.camera);
            CC_EXPECTS(key.camera->getScene() == nullptr || key.camera->getScene() == scene);
            const auto* light = key.light;
            const auto level = key.lightLevel;
            const auto bCastShadow = key.castShadow;
            const auto bProbePass = key.probePass;
            const auto* probe = key.probe;
            const auto& camera = probe ? *probe->getCamera() : *key.camera;
            CC_EXPECTS(frustomCulledResultID.value < frustumCullingResults.size());
            auto& models = frustumCullingResults[frustomCulledResultID.value];
            auto recordBaselineQuery = [&]() {
                render::baseline::recordQuery(
                    frustomCulledResultID.value, models.data(), static_cast<uint32_t>(models.size()),
                    static_cast<uint32_t>(scene->getModels().size()), &camera, light, level, bCastShadow, probe);
            };

#if CC_USE_RENDER_INSTANCE_TABLE
            CameraQuery *query = nullptr;
            // S2 samples every eligible camera group. Only S3 capture requires an admitted batch.
            if (scene::SceneInstances::active()
#if CC_S3_DIRECT_CLIENT
                // removeModels seals the table, not the cameras. On the
                // paired old path there is no source left to synchronize.
                && !(!dispatch && ClientCameraFrame::current && scene->getModels().empty() &&
                     !scene::SceneInstances::current(*scene))
#endif
            ) {
                if (!probe && !light && !bCastShadow && !bProbePass) {
                    const auto id = frustomCulledResultID.value;
                    if (batch && id < batch->count && !batch->queries[id].unsupported) {
                        if (models.empty() && batch->queries[id].capture.allocate(scene->getModels().size())) {
                            query = &batch->queries[id];
                            query->key = key;
                        } else {
                            batch->reject(CameraDispatch::Reason::Storage);
                        }
                    }
                    sampled = query ? query->sample(*scene, skyboxModel) : scene::SceneInstances::sample(*scene, sampled);
                    if (!sampled && query) {
                        batch->reject(CameraDispatch::Reason::InvalidQuery);
                        query->source = nullptr;
                        query = nullptr;
                    }
                } else {
                    sampled = false;
                }
            }
#endif
            if (probe) {
                sceneCulling(
                    skyboxModel,
                    *scene, camera,
                    camera.getFrustum(),
                    bCastShadow,
                    bProbePass,
                    probe,
                    models);
                recordBaselineQuery();
                continue;
            }

            if (light) {
                switch (light->getType()) {
                    case scene::LightType::SPOT:
                        sceneCulling(
                            skyboxModel,
                            *scene, camera,
                            dynamic_cast<const scene::SpotLight*>(light)->getFrustum(),
                            bCastShadow,
                            bProbePass,
                            nullptr,
                            models);
                        recordBaselineQuery();
                        break;
                    case scene::LightType::DIRECTIONAL: {
                        const auto* mainLight = dynamic_cast<const scene::DirectionalLight*>(light);
                        const auto* frustum = getBuiltinShadowFrustum(ppl, camera, mainLight, level);
                        if (frustum) {
                            sceneCulling(
                                skyboxModel,
                                *scene, camera,
                                *frustum,
                                bCastShadow,
                                bProbePass,
                                nullptr,
                                models);
                            recordBaselineQuery();
                        }
                    } break;
                    default:
                        // noop
                        break;
                }
            } else {
#if CC_USE_RENDER_INSTANCE_TABLE
                if (query && batch->single) {
                    query->project();
                    continue; // no legacy scan unless preflight rejects this result
                }
                if (!CameraAdmission::beginLegacyScan(ctx)) return;
#endif
                sceneCulling(
                    skyboxModel,
                    *scene, camera,
                    camera.getFrustum(),
                    bCastShadow,
                    bProbePass,
                    nullptr,
                    models
#if CC_USE_RENDER_INSTANCE_TABLE
                    , query
#endif
                    );
#if CC_USE_RENDER_INSTANCE_TABLE
                if (dispatch && dispatch->aborted) return;
#endif
                recordBaselineQuery();
            }
        }
    }
}

#if CC_USE_RENDER_INSTANCE_TABLE
void SceneCulling::batchFrustumCulling(const NativePipeline& ppl) {
    runFrustumQueries(*this, ppl, nullptr);
}
#endif

namespace {

void executeSphereLightCulling(
    const scene::SphereLight& light,
    const ccstd::vector<const scene::Model*>& frustumCullingResult,
    ccstd::vector<const scene::Model*>& lightBoundsCullingResult) {
    const auto& lightAABB = light.getAABB();
    const auto visibility = light.getVisibility();
    for (const auto* const model : frustumCullingResult) {
        CC_EXPECTS(model);
        if (!isVisible(*model, visibility)) {
            continue;
        }
        const auto* const modelBounds = model->getWorldBounds();
        if (!modelBounds || modelBounds->aabbAabb(lightAABB)) {
            lightBoundsCullingResult.emplace_back(model);
        }
    }
}

void executeSpotLightCulling(
    const scene::SpotLight& light,
    const ccstd::vector<const scene::Model*>& frustumCullingResult,
    ccstd::vector<const scene::Model*>& lightBoundsCullingResult) {
    const auto& lightAABB = light.getAABB();
    const auto& lightFrustum = light.getFrustum();
    const auto visibility = light.getVisibility();
    for (const auto* const model : frustumCullingResult) {
        CC_EXPECTS(model);
        if (!isVisible(*model, visibility)) {
            continue;
        }
        const auto* const modelBounds = model->getWorldBounds();
        if (!modelBounds || (modelBounds->aabbAabb(lightAABB) && modelBounds->aabbFrustum(lightFrustum))) {
            lightBoundsCullingResult.emplace_back(model);
        }
    }
}

void executePointLightCulling(
    const scene::PointLight& light,
    const ccstd::vector<const scene::Model*>& frustumCullingResult,
    ccstd::vector<const scene::Model*>& lightBoundsCullingResult) {
    const auto& lightAABB = light.getAABB();
    const auto visibility = light.getVisibility();
    for (const auto* const model : frustumCullingResult) {
        CC_EXPECTS(model);
        if (!isVisible(*model, visibility)) {
            continue;
        }
        const auto* const modelBounds = model->getWorldBounds();
        if (!modelBounds || modelBounds->aabbAabb(lightAABB)) {
            lightBoundsCullingResult.emplace_back(model);
        }
    }
}

void executeRangedDirectionalLightCulling(
    const scene::RangedDirectionalLight& light,
    const ccstd::vector<const scene::Model*>& frustumCullingResult,
    ccstd::vector<const scene::Model*>& lightBoundsCullingResult) {
    const geometry::AABB rangedDirLightBoundingBox(0.0F, 0.0F, 0.0F, 0.5F, 0.5F, 0.5F);
    // when execute render graph, we should never update world matrix
    // light->getNode()->updateWorldTransform();
    geometry::AABB lightAABB{};
    rangedDirLightBoundingBox.transform(light.getNode()->getWorldMatrix(), &lightAABB);
    const auto visibility = light.getVisibility();
    for (const auto* const model : frustumCullingResult) {
        CC_EXPECTS(model);
        if (!isVisible(*model, visibility)) {
            continue;
        }
        const auto* const modelBounds = model->getWorldBounds();
        if (!modelBounds || modelBounds->aabbAabb(lightAABB)) {
            lightBoundsCullingResult.emplace_back(model);
        }
    }
}

} // namespace

void SceneCulling::batchLightBoundsCulling() {
    for (const auto& [scene, queries] : lightBoundsCullings) {
        CC_ENSURES(scene);
        for (const auto& [key, cullingID] : queries.resultIndex) {
            CC_EXPECTS(key.camera);
            CC_EXPECTS(key.camera->getScene() == scene);
            const auto& frustumCullingResult = frustumCullingResults.at(key.frustumCullingID.value);
            auto& lightBoundsCullingResult = lightBoundsCullingResults.at(cullingID.value);
            CC_EXPECTS(lightBoundsCullingResult.instances.empty());
            switch (key.cullingLight->getType()) {
                case scene::LightType::SPHERE: {
                    const auto* light = dynamic_cast<const scene::SphereLight*>(key.cullingLight);
                    CC_ENSURES(light);
                    executeSphereLightCulling(*light, frustumCullingResult, lightBoundsCullingResult.instances);
                } break;
                case scene::LightType::SPOT: {
                    const auto* light = dynamic_cast<const scene::SpotLight*>(key.cullingLight);
                    CC_ENSURES(light);
                    executeSpotLightCulling(*light, frustumCullingResult, lightBoundsCullingResult.instances);
                } break;
                case scene::LightType::POINT: {
                    const auto* light = dynamic_cast<const scene::PointLight*>(key.cullingLight);
                    CC_ENSURES(light);
                    executePointLightCulling(*light, frustumCullingResult, lightBoundsCullingResult.instances);
                } break;
                case scene::LightType::RANGED_DIRECTIONAL: {
                    const auto* light = dynamic_cast<const scene::RangedDirectionalLight*>(key.cullingLight);
                    CC_ENSURES(light);
                    executeRangedDirectionalLightCulling(*light, frustumCullingResult, lightBoundsCullingResult.instances);
                } break;
                case scene::LightType::DIRECTIONAL:
                case scene::LightType::UNKNOWN:
                default:
                    // noop
                    break;
            }
        }
    }
}

namespace {

bool isBlend(const scene::Pass& pass) {
    bool bBlend = false;
    for (const auto& target : pass.getBlendState()->targets) {
        if (target.blend) {
            bBlend = true;
        }
    }
    return bBlend;
}

#if CC_S3_DIRECT_CLIENT
// Preflight the exact lists and phases before the first queue is filled.
// The table comparison has already checked *every* registration, hidden
// entries included. A dirty Transform updates at the original getter.
bool readyForDraw(const SceneCulling &ctx) {
    for (const auto &[key, target] : ctx.renderQueueIndex) {
        if (target.value >= ctx.numRenderQueues || target.value >= ctx.renderQueues.size() ||
            key.lightBoundsCulledResultID.value != UINT32_MAX ||
            key.frustumCulledResultID.value >= ctx.frustumCullingResults.size()) return false;
        const auto flags = ctx.renderQueues[target.value].sceneFlags;
        const bool blend = any(flags & SceneFlags::BLEND);
        const bool opaque = any(flags & (SceneFlags::OPAQUE | SceneFlags::MASK));
        for (const auto *model : ctx.frustumCullingResults[key.frustumCulledResultID.value]) {
            if (!model) return false;
            for (const auto &sub : model->getSubModels()) {
                if (!sub || !sub->getPasses()) return false;
                const auto &passes = *sub->getPasses();
                for (uint32_t i = 0; i < passes.size(); ++i) {
                    const auto *pass = passes[i].get();
                    if (!pass) return false;
                    if (pass->getPhaseID() != key.queueLayoutID) continue;
                    if (!pass->getBlendState()) return false;
                    if (!(isBlend(*pass) ? blend : opaque)) continue;
                    if ((model->getNode() && !model->getWorldBounds() && !model->getTransform()) ||
                        i >= sub->getShaders().size() || !clientCamera::DirectDevice::geometry(*sub) ||
                        !clientCamera::DirectDevice::pass(*pass, sub->getShader(i))) return false;
                }
            }
        }
    }
    return true;
}
#endif

float computeSortingDepth(const scene::Camera& camera, const scene::Model& model) {
    float depth = 0;
    if (model.getNode()) {
        const auto* node = model.getTransform();
        Vec3 position;
        const auto* bounds = model.getWorldBounds();
        Vec3::subtract(bounds ? bounds->center : node->getWorldPosition(), camera.getPosition(), &position);
        depth = position.dot(camera.getForward());
    }
    return depth;
}

void addRenderObject(
    LayoutGraphData::vertex_descriptor phaseLayoutID,
    const bool bDrawOpaqueOrMask,
    const bool bDrawBlend,
    const bool bDrawProbe,
    const scene::Camera& camera,
    const scene::Model& model,
    NativeRenderQueue& queue) {
    if (bDrawProbe) {
        queue.probeQueue.applyMacro(*kLayoutGraph, model, phaseLayoutID);
    }
    const auto& subModels = model.getSubModels();
    const auto subModelCount = subModels.size();
    for (uint32_t subModelIdx = 0; subModelIdx < subModelCount; ++subModelIdx) {
        const auto& subModel = subModels[subModelIdx];
        const auto& passes = *(subModel->getPasses());
        const auto passCount = passes.size();
        auto probeIt = std::find(queue.probeQueue.probeMap.begin(), queue.probeQueue.probeMap.end(), subModel.get());
        if (probeIt != queue.probeQueue.probeMap.end()) {
            phaseLayoutID = ProbeHelperQueue::getDefaultId(*kLayoutGraph);
        }
        for (uint32_t passIdx = 0; passIdx < passCount; ++passIdx) {
            auto& pass = *passes[passIdx];
            // check phase
            const bool bRenderPhaseAllowed = phaseLayoutID == pass.getPhaseID();
            if (!bRenderPhaseAllowed) {
                continue;
            }

            // check scene flags
            const bool bBlend = isBlend(pass);
            const bool bOpaqueOrMask = !bBlend;
            if (!bDrawBlend && bBlend) {
                // skip transparent object
                continue;
            }
            if (!bDrawOpaqueOrMask && bOpaqueOrMask) {
                // skip opaque object
                continue;
            }

            // add object to queue
            if (pass.getBatchingScheme() == scene::BatchingSchemes::INSTANCING) {
                if (bBlend) {
                    queue.transparentInstancingQueue.add(pass, *subModel, passIdx);
                } else {
                    queue.opaqueInstancingQueue.add(pass, *subModel, passIdx);
                }
            } else {
                // TODO(zhouzhenglong): change camera to frustum
                const float depth = computeSortingDepth(camera, model);
                if (bBlend) {
                    queue.transparentQueue.add(model, depth, subModelIdx, passIdx);
                } else {
                    queue.opaqueQueue.add(model, depth, subModelIdx, passIdx);
                }
            }
        }
    }
}

} // namespace

#if CC_USE_RENDER_INSTANCE_TABLE
static void fillCheckedQueues(SceneCulling &ctx, CameraBatch *batch) {
    if (batch && !batch->finalized) batch->preflight(ctx);
    const auto &renderQueueIndex = ctx.renderQueueIndex;
    auto &renderQueues = ctx.renderQueues;
    const auto &lightBoundsCullingResults = ctx.lightBoundsCullingResults;
    const auto &frustumCullingResults = ctx.frustumCullingResults;
#else
void SceneCulling::fillRenderQueues() {
#endif
    for (const auto& [key, targetID] : renderQueueIndex) {
#if CC_USE_RENDER_INSTANCE_TABLE
        if (!CameraAdmission::intact(ctx)) return;
#endif
        // native queue target
        CC_EXPECTS(targetID.value < renderQueues.size());
        auto& nativeQueue = renderQueues[targetID.value];
        CC_EXPECTS(nativeQueue.empty());

        const auto frustomCulledResultID = key.frustumCulledResultID;
        const auto lightBoundsCullingID = key.lightBoundsCulledResultID;

        // check scene flags
        const bool bDrawBlend = any(nativeQueue.sceneFlags & SceneFlags::BLEND);
        const bool bDrawOpaqueOrMask = any(nativeQueue.sceneFlags & (SceneFlags::OPAQUE | SceneFlags::MASK));
        const bool bDrawShadowCaster = any(nativeQueue.sceneFlags & SceneFlags::SHADOW_CASTER);
        const bool bDrawProbe = any(nativeQueue.sceneFlags & SceneFlags::REFLECTION_PROBE);
        if (!bDrawShadowCaster && !bDrawBlend && !bDrawOpaqueOrMask && !bDrawProbe) {
            // nothing to draw
            continue;
        }

        // render queue info
        const auto phaseLayoutID = key.queueLayoutID;
        CC_EXPECTS(phaseLayoutID != LayoutGraphData::null_vertex());

        // culling source
        CC_EXPECTS(frustomCulledResultID.value < frustumCullingResults.size());
        const auto& sourceModels = [&]() -> const auto& {
            // is culled by light bounds
            if (lightBoundsCullingID.value != 0xFFFFFFFF) {
                CC_EXPECTS(lightBoundsCullingID.value < lightBoundsCullingResults.size());
                return lightBoundsCullingResults.at(lightBoundsCullingID.value).instances;
            }
            // not culled by light bounds
            return frustumCullingResults.at(frustomCulledResultID.value);
        }
        ();

        // skybox
        const auto* camera = nativeQueue.camera;
        CC_EXPECTS(camera);

        // fill native queue
        for (const auto* const model : sourceModels) {
            addRenderObject(
                phaseLayoutID, bDrawOpaqueOrMask, bDrawBlend,
                bDrawProbe, *camera, *model, nativeQueue);
        }

        // post-processing
        nativeQueue.sort();
#if CC_USE_RENDER_INSTANCE_TABLE
        if (auto *report = CameraAdmission::report(ctx)) ++report->queues;
#endif
#if CC_USE_RENDER_INSTANCE_TABLE && CC_USE_RENDER_BASELINE
        if (batch && baseline::isCorrectnessEnabled()) {
            std::fprintf(stderr, "S3 queue %llu %u %u %u %u %u\n",
                         static_cast<unsigned long long>(batch->fence), frustomCulledResultID.value,
                         lightBoundsCullingID.value, targetID.value, phaseLayoutID, unsigned(nativeQueue.sceneFlags));
        }
#endif
    }
}

#if CC_USE_RENDER_INSTANCE_TABLE
void SceneCulling::fillRenderQueues() {
    fillCheckedQueues(*this, nullptr);
}
#endif

void SceneCulling::buildRenderQueues(
    const RenderGraph& rg, const LayoutGraphData& lg,
    const NativePipeline& ppl) {
    kPipelineSceneData = ppl.pipelineSceneData;
    kLayoutGraph = &lg;
    const uint64_t tBaseline = render::baseline::timeStart();
    const uint64_t tCollect = render::baseline::timeStart();
    collectCullingQueries(rg);
    render::baseline::timeEnd(render::baseline::Timer::CullCollect, tCollect);
    const uint64_t tFrustum = render::baseline::timeStart();
#if CC_USE_RENDER_INSTANCE_TABLE
    CameraBatch batch;
    if (CameraAdmission::claim(ppl, rg, *this)) {
        batch.graph = &rg;
        batch.report = CameraAdmission::report(*this);
        batch.single = batch.report && scene::instanceTableStartup::status().state ==
                                         scene::instanceTableStartup::State::Candidate;
        batch.fence = ppl.nativeContext.nextFenceValue;
        batch.begin(numFrustumCulling);
#if CC_S3_DIRECT_CLIENT
        batch.classify(*this);
#endif
        runFrustumQueries(*this, ppl, &batch);
        batch.preflight(*this);
        if (!CameraAdmission::intact(*this)) return;
    } else
#endif
    {
#if CC_USE_RENDER_INSTANCE_TABLE
        if (!CameraAdmission::intact(*this)) return;
        if (auto *report = CameraAdmission::report(*this)) report->reason = CameraDispatch::Reason::NoAdmission;
#endif
        batchFrustumCulling(ppl);
#if CC_USE_RENDER_INSTANCE_TABLE
        if (!CameraAdmission::closeSelection(*this)) return;
#endif
    }
    render::baseline::timeEnd(render::baseline::Timer::CullFrustum, tFrustum);
    const uint64_t tLight = render::baseline::timeStart();
#if CC_USE_RENDER_INSTANCE_TABLE
    if (!CameraAdmission::intact(*this)) return;
#endif
    batchLightBoundsCulling(); // cull frustum-culling's results by light bounds
    render::baseline::timeEnd(render::baseline::Timer::CullLight, tLight);
    const uint64_t tFill = render::baseline::timeStart();
#if CC_USE_RENDER_INSTANCE_TABLE
    if (!CameraAdmission::intact(*this)) return;
#if CC_S3_DIRECT_CLIENT
    if (auto *report = CameraAdmission::report(*this); report && !readyForDraw(*this)) {
        report->aborted = true;
        report->reason = CameraDispatch::Reason::InvalidScene;
        return;
    }
#endif
    if (batch.finalized) {
        fillCheckedQueues(*this, &batch);
    } else
#endif
    {
        fillRenderQueues();
    }
    render::baseline::timeEnd(render::baseline::Timer::QueueFill, tFill);
    render::baseline::afterCulling(this);
    if (render::baseline::isCorrectnessEnabled()) {
        render::baseline::afterCullingTrace(this, &rg, &lg);
    }
    render::baseline::timeEnd(render::baseline::Timer::CullTotal, tBaseline);
}

void SceneCulling::clear() noexcept {
#if CC_USE_RENDER_INSTANCE_TABLE
    scene::SceneInstances::beginGraph();
#endif
    // frustum culling
    frustumCullings.clear();
    for (auto& c : frustumCullingResults) {
        c.clear();
    }
    // light bounds culling
    lightBoundsCullings.clear();
    for (auto& c : lightBoundsCullingResults) {
        c.instances.clear();
        c.lightByteOffset = 0xFFFFFFFF;
    }
    // native render queues
    for (auto& q : renderQueues) {
        q.clear();
    }

    // clear render queue index
    renderQueueIndex.clear();
    // do not clear this->renderQueues, it is reused to avoid memory allocation

    // clear render graph scene vertex query index
    renderQueueQueryIndex.clear();

    // reset all counters
    numFrustumCulling = 0;
    numLightBoundsCulling = 0;
    numRenderQueues = 0;
}

void LightResource::init(const NativeProgramLibrary& programLib, gfx::Device* deviceIn, uint32_t maxNumLightsIn) {
    CC_EXPECTS(!device);
    device = deviceIn;
    programLibrary = &programLib;

    const auto& instanceLayout = programLibrary->localLayoutData;
    const auto attrID = at(programLib.layoutGraph.attributeIndex, std::string_view{"CCForwardLight"});
    const auto& uniformBlock = instanceLayout.uniformBlocks.at(attrID);

    elementSize = boost::alignment::align_up(
        getUniformBlockSize(uniformBlock.members),
        device->getCapabilities().uboOffsetAlignment);
    maxNumLights = maxNumLightsIn;
    binding = programLib.localLayoutData.bindingMap.at(attrID);

    const auto bufferSize = elementSize * maxNumLights;

    lightBuffer = device->createBuffer(gfx::BufferInfo{
        gfx::BufferUsageBit::UNIFORM | gfx::BufferUsageBit::TRANSFER_DST,
        gfx::MemoryUsageBit::HOST | gfx::MemoryUsageBit::DEVICE,
        bufferSize,
        elementSize,
    });
    firstLightBufferView = device->createBuffer({lightBuffer, 0, elementSize});

    cpuBuffer.resize(bufferSize);
    lights.reserve(maxNumLights);
    lightIndex.reserve(maxNumLights);

    CC_ENSURES(elementSize);
    CC_ENSURES(maxNumLights);

    resized = true;
}

uint32_t LightResource::addLight(
    const scene::Light* light,
    bool bHDR,
    float exposure,
    const scene::Shadows* shadowInfo) {
    // already added
    auto iter = lightIndex.find(light);
    if (iter != lightIndex.end()) {
        return iter->second * elementSize;
    }

    // resize buffer
    if (lights.size() == maxNumLights) {
        resized = true;
        maxNumLights *= 2;
        const auto bufferSize = elementSize * maxNumLights;
        lightBuffer->resize(bufferSize);
        firstLightBufferView = device->createBuffer({lightBuffer, 0, elementSize});
        cpuBuffer.resize(bufferSize);
        lights.reserve(maxNumLights);
        lightIndex.reserve(maxNumLights);
    }
    CC_ENSURES(lights.size() < maxNumLights);

    // add light
    const auto lightID = static_cast<uint32_t>(lights.size());
    lights.emplace_back(light);
    auto res = lightIndex.emplace(light, lightID);
    CC_ENSURES(res.second);

    // update buffer
    const auto offset = elementSize * lightID;
    setLightUBO(light, bHDR, exposure, shadowInfo, cpuBuffer.data() + offset, elementSize);

    return lightID * elementSize;
}

void LightResource::buildLights(
    SceneCulling& sceneCulling,
    bool bHDR,
    const scene::Shadows* shadowInfo) {
    // build light buffer
    for (const auto& [scene, lightBoundsCullings] : sceneCulling.lightBoundsCullings) {
        for (const auto& [key, lightBoundsCullingID] : lightBoundsCullings.resultIndex) {
            float exposure = 1.0F;
            if (key.camera) {
                exposure = key.camera->getExposure();
            } else if (key.probe && key.probe->getCamera()) {
                exposure = key.probe->getCamera()->getExposure();
            } else {
                CC_EXPECTS(false);
            }
            const auto lightByteOffset = addLight(
                key.cullingLight,
                bHDR,
                exposure,
                shadowInfo);

            // save light byte offset for each light bounds culling
            auto& result = sceneCulling.lightBoundsCullingResults.at(lightBoundsCullingID.value);
            result.lightByteOffset = lightByteOffset;
        }
    }

    // assign light byte offset to each queue
    for (const auto& [sceneID, desc] : sceneCulling.renderQueueQueryIndex) {
        if (desc.lightBoundsCulledResultID.value == 0xFFFFFFFF) {
            continue;
        }
        const auto lightByteOffset = sceneCulling.lightBoundsCullingResults
                                         .at(desc.lightBoundsCulledResultID.value)
                                         .lightByteOffset;

        sceneCulling.renderQueues.at(desc.renderQueueTarget.value).lightByteOffset = lightByteOffset;
    }
}

void LightResource::clear() {
    std::fill(cpuBuffer.begin(), cpuBuffer.end(), 0);
    lights.clear();
    lightIndex.clear();
}

void LightResource::buildLightBuffer(gfx::CommandBuffer* cmdBuffer) const {
    if (lights.empty()) {
        return;
    }
    cmdBuffer->updateBuffer(
        lightBuffer,
        cpuBuffer.data(),
        static_cast<uint32_t>(lights.size()) * elementSize);
}

void LightResource::tryUpdateRenderSceneLocalDescriptorSet(const SceneCulling& sceneCulling) {
    if (sceneCulling.lightBoundsCullingResults.empty()) {
        return;
    }

    for (const auto& [scene, culling] : sceneCulling.frustumCullings) {
        for (const auto& model : scene->getModels()) {
            CC_EXPECTS(model);
            for (const auto& submodel : model->getSubModels()) {
                auto* set = submodel->getDescriptorSet();
                const auto& prev = set->getBuffer(binding);
                if (resized || prev != firstLightBufferView) {
                    set->bindBuffer(binding, firstLightBufferView);
                    set->update();
                }
            }
        }
    }
    resized = false;
}

} // namespace render

} // namespace cc

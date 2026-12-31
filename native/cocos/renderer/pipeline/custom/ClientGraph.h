#pragma once
#include "scene/instance-table/ClientCamera.h"

#if CC_S3_DIRECT_CLIENT
#include "core/Root.h"
#include "core/assets/Material.h"
#include "scene/RenderScene.h"
#include "scene/DirectionalLight.h"
#include "scene/instance-table/SceneInstances.h"
#include "NativePipelineTypes.h"

namespace cc::render {
// A bounded-lifetime, lossless value comparison inside the same process.
// No reference to a table row, JS object or borrowed list survives endSetup.
struct ClientGraph final {
    std::string bytes;
    template<class T>
    void value(const T &x) {
        static_assert(std::is_trivially_copyable_v<T>);
        bytes.append(reinterpret_cast<const char *>(&x), sizeof(x));
    }
    template<class T>
    void text(const T &x) {
        value(x.size());
        if (!x.empty()) bytes.append(x.data(), x.size());
    }
    void bindings(const RenderData &data) {
        text(data.custom);
        value(data.constants.size());
        for (const auto &[id, c] : data.constants) { value(id); text(c); }
        value(data.buffers.size());
        for (const auto &[id, b] : data.buffers) { value(id); value(b.get()); }
        value(data.textures.size());
        for (const auto &[id, t] : data.textures) { value(id); value(t.get()); }
        value(data.samplers.size());
        for (const auto &[id, s] : data.samplers) { value(id); value(s); }
    }
    void resource(const ResourceGraph &g, uint32_t id) {
        value(id);
        const auto &desc = g.getDesc(id);
        value(desc.dimension); value(desc.alignment); value(desc.width); value(desc.height);
        value(desc.depthOrArraySize); value(desc.mipLevels); value(desc.format);
        value(desc.sampleCount); value(desc.textureFlags); value(desc.flags); value(desc.viewType);
        value(g.getTraits(id).residency);
        value(g.holds<ManagedTexture_>(id));
        if (g.holds<ManagedTexture_>(id)) value(g.value(ManagedTexture_{}, id).texture.get());
        value(g.holds<Swapchain_>(id));
        if (g.holds<Swapchain_>(id)) {
            const auto &out = g.value(Swapchain_{}, id);
            value(out.swapchain); value(out.renderWindow); value(out.generation);
            value(out.texture); value(out.isDepthStencil);
        }
    }
    bool collect(const NativePipeline &p) {
        const auto &g = p.renderGraph;
        const auto *root = Root::getInstance();
        if (!root || root != ClientCameraFrame::current->root || root->getPipeline() != &p) return false;
        value(p.device);
        value(p.swapchain);
        value(g.num_vertices());
        value(g.sortedVertices.size());
        for (const auto v : g.sortedVertices) value(v);
        bindings(g.globalRenderData);
        for (uint32_t i = 0; i < g.num_vertices(); ++i) {
            value(g.get_parent(i));
            text(g.getName(i));
            text(g.getLayout(i));
            bindings(g.getData(i));
            value(g.outEdges[i].size());
            for (const auto v : g.outEdges[i]) value(v);
            value(g.holds<Scene_>(i));
            value(g.holds<Queue_>(i));
            value(g.holds<RasterPass_>(i));
            value(g.holds<Blit_>(i));
            if (g.holds<Scene_>(i)) {
                const auto &s = g.value(Scene_{}, i);
                value(&s); value(s.scene); value(s.camera);
                value(s.flags); value(s.cullingFlags); value(s.light.light.get());
                value(s.light.probe); value(s.light.level); value(s.light.culledByLight);
                value(s.shadingLight.get());
                if (!s.scene || !s.camera) return false;
                const auto &owners = root->getScenes();
                if (std::none_of(owners.begin(), owners.end(), [&](const auto &item) {
                        return item.get() == s.scene;
                    })) return false;
                if (s.shadingLight) {
                    value(s.scene->getMainLight());
                    value(s.shadingLight->getType());
                    value(s.shadingLight->getScene());
                    value(s.shadingLight->getNode());
                    if (auto *sun = dynamic_cast<const scene::DirectionalLight *>(s.shadingLight.get()))
                        value(sun->isShadowEnabled());
                }
                const auto &registered = s.scene->getCameras();
                if (std::find(registered.begin(), registered.end(), s.camera) == registered.end()) return false;
                const auto *state = scene::SceneInstances::current(*s.scene);
                value(state ? state->lifetime() : uint64_t{});
                value(s.camera->getCameraId());
                value(s.camera->getScene());
                value(s.camera->getWindow());
                value(s.camera->getNode());
                // Visibility, transform and frustum are legal late inputs.
            } else if (g.holds<Blit_>(i)) {
                const auto &blit = g.value(Blit_{}, i);
                value(&blit); value(blit.material.get()); value(blit.passID);
                value(blit.sceneFlags); value(blit.blitType); value(blit.camera);
                if (blit.blitType == BlitType::DRAW_2D && blit.camera) {
                    const auto &list = root->getCameraList();
                    if (std::find(list.begin(), list.end(), blit.camera) == list.end()) return false;
                    value(blit.camera->getCameraId()); value(blit.camera->getScene());
                    value(blit.camera->getWindow());
                }
                if (blit.blitType == BlitType::FULLSCREEN_QUAD) {
                    if (!blit.material || !blit.material->getPasses() ||
                        blit.passID >= blit.material->getPasses()->size()) return false;
                    auto *pass = blit.material->getPasses()->at(blit.passID).get();
                    if (!pass) return false;
                    value(pass); value(pass->getPhaseID()); value(pass->getDescriptorSet());
                    if (blit.camera) {
                        const auto &list = root->getCameraList();
                        if (std::find(list.begin(), list.end(), blit.camera) == list.end()) return false;
                        value(blit.camera->getCameraId()); value(blit.camera->getScene());
                        value(blit.camera->getWindow());
                    }
                }
                value(blit.models.size());
                for (const auto &model : blit.models) value(model.get());
            } else if (g.holds<Queue_>(i)) {
                const auto &q = g.value(Queue_{}, i);
                value(&q); value(q.hint); value(q.phaseID); value(q.passLayoutID); value(q.viewport);
            } else if (g.holds<RasterPass_>(i)) {
                const auto &pass = g.value(RasterPass_{}, i);
                value(&pass); value(pass.width); value(pass.height); value(pass.count);
                value(pass.quality); value(pass.viewport); value(pass.showStatistics);
                text(pass.versionName); value(pass.version);
                value(pass.textures.size());
                for (const auto &[name, stages] : pass.textures) { text(name); value(stages); }
                value(pass.computeViews.size());
                for (const auto &[name, inputs] : pass.computeViews) {
                    text(name);
                    const auto resource = p.resourceGraph.find(name);
                    if (resource == ResourceGraph::null_vertex()) return false;
                    this->resource(p.resourceGraph, resource);
                    value(inputs.size());
                    for (const auto &input : inputs) {
                        text(input.name); value(input.accessType); value(input.plane);
                        value(input.clearFlags); value(input.clearValueType); value(input.clearValue);
                        value(input.shaderStageFlags);
                    }
                }
                value(pass.rasterViews.size());
                for (const auto &[name, v] : pass.rasterViews) {
                    text(name); text(v.slotName); text(v.slotName1); value(v.slotID);
                    value(v.accessType); value(v.attachmentType); value(v.loadOp); value(v.storeOp);
                    value(v.clearFlags); value(v.clearColor); value(v.shaderStageFlags);
                    const auto id = p.resourceGraph.find(name);
                    if (id == ResourceGraph::null_vertex()) return false;
                    resource(p.resourceGraph, id);
                }
            }
        }
        return true;
    }
};
} // namespace cc::render
#endif

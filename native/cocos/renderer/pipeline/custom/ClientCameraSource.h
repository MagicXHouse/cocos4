#pragma once
#include "scene/instance-table/ClientCamera.h"

#if CC_S3_DIRECT_CLIENT
#include "NativePipelineTypes.h"
#include "NativeCameraPass.h"
#include "ClientGraph.h"
#include "core/Root.h"
#include "scene/RenderWindow.h"
#include "scene/instance-table/SceneInstances.h"
#include "renderer/gfx-vulkan/VKDevice.h"
#include "renderer/gfx-vulkan/VKCommandBuffer.h"
#include "renderer/gfx-vulkan/VKQueue.h"
#include "renderer/gfx-vulkan/VKSwapchain.h"
#include "renderer/gfx-vulkan/VKInputAssembler.h"
#include "renderer/gfx-vulkan/VKBuffer.h"
#include "renderer/gfx-vulkan/VKTexture.h"
#include "renderer/gfx-vulkan/VKDescriptorSet.h"
#include "renderer/gfx-vulkan/VKShader.h"

namespace cc::render {
namespace clientCamera {

struct DirectDevice final {
    static bool supported(const NativePipeline &p) noexcept {
        return dynamic_cast<gfx::CCVKDevice *>(p.device) && p.device == gfx::CCVKDevice::getInstance() &&
               p.device == gfx::Device::getInstance() && dynamic_cast<gfx::CCVKQueue *>(p.device->getQueue()) &&
               dynamic_cast<gfx::CCVKSwapchain *>(p.swapchain) && p.getCommandBuffers().size() == 1 &&
               dynamic_cast<gfx::CCVKCommandBuffer *>(p.device->getCommandBuffer()) &&
               p.device->getCommandBuffer() == p.getCommandBuffers().front();
    }

    static bool idle(const NativePipeline &p) noexcept {
        return static_cast<gfx::CCVKCommandBuffer *>(p.device->getCommandBuffer())->idleForCamera();
    }

    static bool acquired(const NativePipeline &p, const ClientCameraFrame &frame) noexcept {
        if (!supported(p)) return false;
        auto *device = static_cast<gfx::CCVKDevice *>(p.device);
        auto *commands = device->getCommandBuffer();
        const auto *swap = static_cast<gfx::CCVKSwapchain *>(p.swapchain)->gpuSwapchain();
        return device->gpuDevice() && device->gpuDevice()->vkDevice && swap && swap->vkSwapchain &&
               swap->curImageIndex < swap->swapchainImages.size() &&
               commands->getQueue() == device->getQueue() && commands->getType() == gfx::CommandBufferType::PRIMARY &&
               static_cast<gfx::CCVKQueue *>(device->getQueue())->gpuQueue() &&
               static_cast<gfx::CCVKQueue *>(device->getQueue())->gpuQueue()->vkQueue &&
               ClientFlight::matches(frame.acquisition, device, device->getQueue(), p.swapchain,
                                     commands, device->gpuFencePool(), device->gpuDevice()->curBackBufferIndex);
    }

    static bool validBuffer(const gfx::CCVKGPUBufferView *v) noexcept {
        return v && v->cameraOwnerAlive && v->range && v->gpuBuffer && v->gpuBuffer->vkBuffer &&
               v->offset <= v->gpuBuffer->size && v->range <= v->gpuBuffer->size - v->offset;
    }

    static bool validTexture(const gfx::CCVKGPUTextureView *v) noexcept {
        if (!v || !v->cameraOwnerAlive || !v->gpuTexture || v->gpuTexture->externalVKImage) return false;
        const auto *sc = v->gpuTexture->swapchain;
        if (!sc) return v->gpuTexture->vkImage && v->vkImageView;
        const auto index = sc->curImageIndex;
        return index < v->swapchainVkImageViews.size() && v->swapchainVkImageViews[index] &&
               index < v->gpuTexture->swapchainVkImages.size() && v->gpuTexture->swapchainVkImages[index];
    }

    static bool buffer(const gfx::Buffer *obj) noexcept {
        const auto *b = dynamic_cast<const gfx::CCVKBuffer *>(obj);
        return b && b->getSize() && validBuffer(b->gpuBufferView());
    }

    static bool texture(const gfx::Texture *obj) noexcept {
        const auto *t = dynamic_cast<const gfx::CCVKTexture *>(obj);
        return t && t->getSize() && validTexture(t->gpuTextureView());
    }

    static bool set(const gfx::DescriptorSet *obj) noexcept {
        const auto *ds = dynamic_cast<const gfx::CCVKDescriptorSet *>(obj);
        if (!ds || !ds->cameraBindingsCurrent()) return false;
        const auto &gpu = *ds->gpuDescriptorSet();
        const auto slot = ClientFlight::acquired.slot;
        if (slot >= gpu.instances.size() || !gpu.instances[slot].vkDescriptorSet) return false;
        for (const auto &entry : gpu.gpuDescriptors) {
            if (entry.gpuBufferView && !validBuffer(entry.gpuBufferView.get())) return false;
            if (entry.gpuTextureView && (!validTexture(entry.gpuTextureView.get()) ||
                                         entry.gpuTextureView->gpuTexture->swapchain)) return false;
            if (entry.gpuSampler && !entry.gpuSampler->vkSampler) return false;
        }
        return true;
    }

    static bool sampled(const gfx::DescriptorSet *bound, uint32_t binding, const gfx::Texture *texture) noexcept {
        if (!set(bound) || !DirectDevice::texture(texture)) return false;
        const auto &indices = bound->getLayout()->getDescriptorIndices();
        if (binding >= indices.size()) return false;
        const auto index = indices[binding];
        const auto &gpu = *static_cast<const gfx::CCVKDescriptorSet *>(bound)->gpuDescriptorSet();
        const auto &infos = gpu.instances[ClientFlight::acquired.slot].descriptorInfos;
        if (index >= gpu.gpuDescriptors.size() || index >= infos.size()) return false;
        const auto &entry = gpu.gpuDescriptors[index];
        const auto *view = static_cast<const gfx::CCVKTexture *>(texture)->gpuTextureView();
        if (entry.type != gfx::DescriptorType::SAMPLER_TEXTURE || entry.gpuTextureView.get() != view ||
            bound->getTexture(binding) != texture) return false;
        // A null optional CPU sampler means the device default initialized
        // in CCVKDescriptorSet::doInit. Check the actual per-slot pair.
        const auto *sampler = entry.gpuSampler ? entry.gpuSampler.get()
                                               : gfx::CCVKDevice::getInstance()->gpuDevice()->defaultSampler.get();
        return sampler && sampler->vkSampler && infos[index].image.sampler == sampler->vkSampler &&
               infos[index].image.imageView == view->vkImageView;
    }

    static bool input(const gfx::InputAssembler *input) noexcept {
        const auto *ia = dynamic_cast<const gfx::CCVKInputAssembler *>(input);
        if (!ia || !ia->gpuInputAssembler() || ia->getVertexBuffers().empty() || ia->getIndirectBuffer()) return false;
        const auto &gpu = *ia->gpuInputAssembler();
        if (gpu.gpuIndirectBuffer || gpu.gpuVertexBuffers.size() != ia->getVertexBuffers().size() ||
            !!gpu.gpuIndexBuffer != !!ia->getIndexBuffer()) return false;
        for (const auto &v : gpu.gpuVertexBuffers) if (!validBuffer(v.get())) return false;
        return !gpu.gpuIndexBuffer || validBuffer(gpu.gpuIndexBuffer.get());
    }

    static bool geometry(const scene::SubModel &sub) noexcept {
        return input(sub.getInputAssembler()) && set(sub.getDescriptorSet());
    }

    static bool pass(const scene::Pass &pass, const gfx::Shader *shader) noexcept {
        return set(pass.getDescriptorSet()) && dynamic_cast<const gfx::CCVKShader *>(shader) &&
               !shader->getStages().empty();
    }

    static bool outputs(const NativePipeline &p, const RasterPass &pass) noexcept {
        bool color = false;
        for (const auto &[name, view] : pass.rasterViews) {
            const auto id = p.resourceGraph.find(name);
            if (id == ResourceGraph::null_vertex() || !p.resourceGraph.holds<Swapchain_>(id)) return false;
            const auto &sc = p.resourceGraph.value(Swapchain_{}, id);
            if (sc.swapchain != p.swapchain) return false;
            if (sc.isDepthStencil) {
                if (!texture(p.swapchain->getDepthStencilTexture())) return false;
            } else {
                if (color || !texture(p.swapchain->getColorTexture())) return false;
                color = true;
            }
        }
        return color;
    }
};

enum class Decision { Legacy, Invalid, Ready };

// All consumers, including those the dispatcher may subsequently prune,
// must belong to the same closed main-window camera graph.
struct Source final {
    ClientCameraFrame *frame{};
    ClientFlight flight;
    CameraDispatch result{};
    const scene::RenderScene *sceneOwner{};
    const NativePipeline *pipeline{};
    uint32_t generation{};

    static bool ordinaryHost(const NativePipeline &p, const RenderGraph &graph) noexcept {
        const auto &hooks = p.custom;
        if (p.profiler || !p.builtinCSMs.empty() || hooks.currentContext || !hooks.contexts.empty() ||
            !hooks.renderPasses.empty() || !hooks.renderSubpasses.empty() || !hooks.computePasses.empty() ||
            !hooks.computeSubpasses.empty() || !hooks.renderQueues.empty() ||
            !graph.num_vertices() || graph.num_vertices() > 16) return false;
        return true;
    }

    static bool closed(const NativePipeline &p, const RenderGraph &graph) noexcept {
        if (!ordinaryHost(p, graph)) return false;
        unsigned views = 0;
#pragma push_macro("OPAQUE")
#undef OPAQUE
        // The built-in command map is only looked up for a nonempty
        // RenderData::custom. These scene flags alone never call a hook.
        constexpr auto draw = SceneFlags::OPAQUE | SceneFlags::MASK | SceneFlags::BLEND;
        constexpr auto flags = draw | SceneFlags::GEOMETRY | SceneFlags::UI;
#pragma pop_macro("OPAQUE")
        for (uint32_t i = 0; i < graph.num_vertices(); ++i) {
            if (!graph.getData(i).custom.empty()) return false;
            if (graph.holds<RasterPass_>(i)) {
                const auto &pass = graph.value(RasterPass_{}, i);
                if (pass.showStatistics || !pass.computeViews.empty() || !pass.textures.empty() ||
                    pass.subpassGraph.num_vertices() || pass.count != 1 || pass.rasterViews.empty() ||
                    pass.rasterViews.size() > 2 || graph.get_parent(i) != RenderGraph::null_vertex()) return false;
            } else if (graph.holds<Queue_>(i)) {
                if (graph.get_parent(i) >= i || !graph.holds<RasterPass_>(graph.get_parent(i)) ||
                    graph.value(Queue_{}, i).phaseID == LayoutGraphData::null_vertex()) return false;
            } else if (graph.holds<Scene_>(i)) {
                if (graph.get_parent(i) >= i || !graph.holds<Queue_>(graph.get_parent(i))) return false;
                const auto &data = graph.value(Scene_{}, i);
                if (!any(data.flags & draw) || (data.flags & flags) != data.flags ||
                    data.light.light || data.light.probe || data.shadingLight || data.light.level ||
                    data.light.culledByLight || data.cullingFlags != CullingFlags::CAMERA_FRUSTUM) return false;
                ++views;
            } else {
                return false;
            }
        }
        return views && views <= 6;
    }


    // A second, exact shape produced by the no-light post-process builder.
    // No render hook, UI batch, profiler draw or light-bound result is
    // certified here. All queues and the final camera quad still execute.
    static bool forward(const NativePipeline &p, const RenderGraph &g) noexcept {
        const auto &hooks = p.custom;
        if (p.profiler || !p.builtinCSMs.empty() || hooks.currentContext || !hooks.contexts.empty() ||
            !hooks.renderPasses.empty() || !hooks.renderSubpasses.empty() || !hooks.computePasses.empty() ||
            !hooks.computeSubpasses.empty() || !hooks.renderQueues.empty() ||
            g.num_vertices() != 9 || g.scenes.size() != 2 || g.rasterPasses.size() != 2 ||
            g.blits.size() != 1 || !g.holds<RasterPass_>(0) || !g.holds<RasterPass_>(6) ||
            !g.holds<Scene_>(2) || !g.holds<Scene_>(5) || !g.holds<Blit_>(8)) return false;
        constexpr uint32_t none = RenderGraph::null_vertex();
        constexpr uint32_t parents[]{none, 0, 1, 0, 0, 4, none, 6, 7};
        for (uint32_t i = 0; i < 9; ++i) {
            if (!g.getData(i).custom.empty() || g.get_parent(i) != parents[i]) return false;
        }
        for (auto i : {1U, 3U, 4U, 7U}) {
            if (!g.holds<Queue_>(i) || g.getLayout(i) != (i == 3 ? "forward-add" : "default") ||
                g.value(Queue_{}, i).phaseID == LayoutGraphData::null_vertex()) return false;
        }
        if (g.getLayout(0) != "default" || g.getLayout(6) != "post-process") return false;
        const auto &first = g.value(Scene_{}, 2);
        const auto &second = g.value(Scene_{}, 5);
#pragma push_macro("OPAQUE")
#undef OPAQUE
        if (first.flags != (SceneFlags::OPAQUE | SceneFlags::MASK | SceneFlags::GEOMETRY) ||
            second.flags != (SceneFlags::BLEND | SceneFlags::UI | SceneFlags::GEOMETRY)) return false;
#pragma pop_macro("OPAQUE")
        if (!first.scene || !first.camera || first.scene != second.scene || first.camera != second.camera ||
            !first.scene->getBatches().empty()) return false;
        for (const auto &s : g.scenes) {
            if (s.light.light || s.light.probe || s.shadingLight || s.light.level || s.light.culledByLight ||
                s.cullingFlags != CullingFlags::CAMERA_FRUSTUM) return false;
        }
        for (const auto &pass : g.rasterPasses) {
            if (pass.subpassGraph.num_vertices() || pass.count != 1 || !pass.textures.empty() ||
                !pass.width || !pass.height) return false;
        }
        const auto &src = g.value(RasterPass_{}, 0);
        const auto &dst = g.value(RasterPass_{}, 6);
        if (!src.computeViews.empty() || src.rasterViews.size() != 2 || dst.rasterViews.size() != 1 ||
            dst.computeViews.size() != 1 || dst.rasterViews.begin()->second.accessType == AccessType::READ ||
            dst.rasterViews.begin()->second.storeOp != gfx::StoreOp::STORE) return false;
        const auto &[name, inputs] = *dst.computeViews.begin();
        if (inputs.size() != 1 || inputs.front().name != "inputTexture" ||
            inputs.front().accessType != AccessType::READ || inputs.front().plane ||
            inputs.front().clearFlags != gfx::ClearFlagBit::NONE) return false;
        bool color = false;
        for (const auto &[output, view] : src.rasterViews) {
            const auto id = p.resourceGraph.find(output);
            if (id == ResourceGraph::null_vertex() || !p.resourceGraph.holds<ManagedTexture_>(id) ||
                p.resourceGraph.getTraits(id).residency != ResourceResidency::MANAGED ||
                view.accessType == AccessType::READ || view.storeOp != gfx::StoreOp::STORE) return false;
            const auto &desc = p.resourceGraph.getDesc(id);
            if (desc.width != src.width || desc.height != src.height ||
                desc.sampleCount != gfx::SampleCount::X1) return false;
            if (output == name) {
                if (view.attachmentType != AttachmentType::RENDER_TARGET) return false;
                color = true;
            } else if (view.attachmentType != AttachmentType::DEPTH_STENCIL) return false;
        }
        const auto &quad = g.value(Blit_{}, 8);
        return color && quad.blitType == BlitType::FULLSCREEN_QUAD && quad.models.empty() &&
               quad.camera == first.camera && !quad.passID && quad.sceneFlags == SceneFlags::NONE;
    }

    // The built-in forward pass shades with the main directional light.
    // getOrCreateLightBoundsCulling returns no separate result for that light.
    // Keep the UI scene and its sibling DRAW_2D queue in the original graph.
    static bool builtin(const NativePipeline &p, const RenderGraph &g) noexcept {
        if (!ordinaryHost(p, g) || !p.programLibrary || g.rasterPasses.size() != 1 ||
            g.scenes.size() != 3 || g.blits.size() != 1 || g.renderQueues.size() != 4) return false;
        const auto &layout = p.programLibrary->layoutGraph;
        const auto stage = layout.locate("default");
        if (stage == LayoutGraphData::null_vertex()) return false;
        const auto phase = layout.locate("default", stage);
        if (phase == LayoutGraphData::null_vertex()) return false;
        const auto &first = g.scenes.front();
        if (!first.camera || !first.scene || !first.scene->getBatches().empty()) return false;
        auto *sun = first.scene->getMainLight();
        if (!sun || sun->getType() != scene::LightType::DIRECTIONAL || sun->isShadowEnabled() ||
            sun->getScene() != first.scene || !sun->getNode()) return false;
#pragma push_macro("OPAQUE")
#undef OPAQUE
        constexpr SceneFlags requests[]{SceneFlags::OPAQUE | SceneFlags::MASK, SceneFlags::BLEND, SceneFlags::UI};
#pragma pop_macro("OPAQUE")
        constexpr auto none = RenderGraph::null_vertex();
        uint32_t passID = none, pending = none;
        unsigned request = 0;
        for (uint32_t i = 0; i != g.num_vertices(); ++i) {
            if (!g.getData(i).custom.empty()) return false;
            const auto parent = g.get_parent(i);
            if (g.holds<RasterPass_>(i)) {
                const auto &pass = g.value(RasterPass_{}, i);
                if (parent != none || g.getLayout(i) != "default" || pass.showStatistics ||
                    !pass.computeViews.empty() || !pass.textures.empty() || pass.subpassGraph.num_vertices() ||
                    pass.count != 1 || pass.rasterViews.size() != 2 || !pass.width || !pass.height) return false;
                passID = i;
            } else if (g.holds<Queue_>(i)) {
                const auto &q = g.value(Queue_{}, i);
                if (passID == none || parent != passID || pending != none || g.getLayout(i) != "default" ||
                    q.phaseID != phase || (q.passLayoutID != stage && q.passLayoutID != none) ||
                    q.hint != (request ? QueueHint::BLEND : QueueHint::NONE)) return false;
                pending = i;
            } else {
                if (pending == none || parent != pending) return false;
                pending = none;
                if (g.holds<Scene_>(i)) {
                    const auto &s = g.value(Scene_{}, i);
                    const bool lit = request < 2;
                    if (request >= 3 || s.flags != requests[request] || s.camera != first.camera ||
                        s.scene != first.scene || s.light.light || s.light.probe || s.light.level ||
                        s.light.culledByLight || s.shadingLight.get() != (lit ? sun : nullptr) ||
                        s.cullingFlags != (lit ? CullingFlags::CAMERA_FRUSTUM | CullingFlags::LIGHT_BOUNDS
                                              : CullingFlags::CAMERA_FRUSTUM)) return false;
                } else if (g.holds<Blit_>(i)) {
                    const auto &ui = g.value(Blit_{}, i);
                    if (request != 3 || ui.blitType != BlitType::DRAW_2D || ui.camera != first.camera ||
                        ui.material || ui.passID != none || ui.sceneFlags != SceneFlags::NONE ||
                        !ui.models.empty()) return false;
                } else return false;
                ++request;
            }
        }
        return request == 4 && pending == none;
    }

    bool postProcess{};
    bool builtinPass{};

    // The Vulkan window has no backbuffer depth. Validate the managed
    // attachment before use, then compare the actual mounted framebuffer,
    // including a cached one, before recording any render-pass commands.
    bool windowAttachments(bool mounted = false, const gfx::Framebuffer *target = nullptr) const noexcept {
        const auto &p = *pipeline;
        const auto &pass = p.renderGraph.rasterPasses.front();
        auto *color = p.swapchain->getColorTexture();
        if (!DirectDevice::texture(color) || p.swapchain->getGeneration() != generation ||
            color->getInfo().width != pass.width || color->getInfo().height != pass.height ||
            color->getInfo().samples != gfx::SampleCount::X1) return false;
        const auto *swap = static_cast<gfx::CCVKSwapchain *>(p.swapchain)->gpuSwapchain();
        const auto *vkColor = static_cast<const gfx::CCVKTexture *>(color)->gpuTextureView()->gpuTexture.get();
        if (vkColor->swapchain != swap || vkColor->width != pass.width || vkColor->height != pass.height ||
            vkColor->samples != gfx::SampleCount::X1 || vkColor->format != color->getFormat()) return false;
        constexpr auto common = ResourceFlags::INPUT_ATTACHMENT | ResourceFlags::SAMPLED |
                                ResourceFlags::TRANSFER_SRC | ResourceFlags::TRANSFER_DST;
        bool window = false, depth = false;
        for (const auto &[name, view] : pass.rasterViews) {
            const auto id = p.resourceGraph.find(name);
            if (id == ResourceGraph::null_vertex() || view.accessType == AccessType::READ) return false;
            const auto &desc = p.resourceGraph.getDesc(id);
            if (desc.dimension != ResourceDimension::TEXTURE2D || desc.viewType != gfx::TextureType::TEX2D ||
                desc.width != pass.width ||
                desc.height != pass.height || desc.sampleCount != gfx::SampleCount::X1 ||
                desc.mipLevels != 1 || desc.depthOrArraySize != 1) return false;
            const auto residency = p.resourceGraph.getTraits(id).residency;
            if (view.attachmentType == AttachmentType::RENDER_TARGET) {
                if (!p.resourceGraph.holds<Swapchain_>(id) || residency != ResourceResidency::BACKBUFFER ||
                    desc.format != color->getFormat() || desc.flags != (common | ResourceFlags::COLOR_ATTACHMENT) ||
                    desc.textureFlags != gfx::TextureFlagBit::NONE ||
                    view.storeOp != gfx::StoreOp::STORE) return false;
                const auto &sc = p.resourceGraph.value(Swapchain_{}, id);
                if (sc.swapchain != p.swapchain || sc.texture != color || sc.isDepthStencil ||
                    (mounted && sc.generation != generation) ||
                    (target && (target->getColorTextures().size() != 1 ||
                                target->getColorTextures().front() != color))) return false;
                window = true;
            } else if (view.attachmentType == AttachmentType::DEPTH_STENCIL) {
                if (!p.resourceGraph.holds<ManagedTexture_>(id) || residency != ResourceResidency::MANAGED ||
                    desc.format != gfx::Format::DEPTH_STENCIL ||
                    desc.textureFlags != gfx::TextureFlagBit::MUTABLE_VIEW_FORMAT ||
                    desc.flags != (common | ResourceFlags::DEPTH_STENCIL_ATTACHMENT) ||
                    view.storeOp != gfx::StoreOp::DISCARD) return false;
                const auto &managed = p.resourceGraph.value(ManagedTexture_{}, id);
                auto *ds = managed.texture.get();
                // updateDepthStencilImpl invalidates the framebuffer on resize.
                // The previous allocation can remain until ResourceGraph::mount.
                if (mounted && (!ds || !managed.checkResource(desc))) return false;
                if (target && target->getDepthStencilTexture() != ds) return false;
                if (ds) {
                    if (!DirectDevice::texture(ds)) return false;
                    const auto *image = static_cast<const gfx::CCVKTexture *>(ds)->gpuTextureView()->gpuTexture.get();
                    if (image->swapchain || image->samples != desc.sampleCount ||
                        image->format != desc.format || image->type != desc.viewType ||
                        (image->usage & gfx::TextureUsageBit::DEPTH_STENCIL_ATTACHMENT) == gfx::TextureUsageBit::NONE ||
                        (mounted && (image->width != desc.width || image->height != desc.height))) return false;
                }
                depth = true;
            } else return false;
        }
        return window && depth;
    }

    bool forwardResources() const noexcept {
        const auto &g = pipeline->renderGraph;
        const auto &quad = g.value(Blit_{}, 8);
        if (!DirectDevice::outputs(*pipeline, g.value(RasterPass_{}, 6)) ||
            !DirectDevice::input(pipeline->nativeContext.fullscreenQuad.quadIA.get()) ||
            !quad.material || !quad.material->getPasses() || quad.material->getPasses()->empty()) return false;
        auto *pass = quad.material->getPasses()->front().get();
        if (!pass || typeid(*pass) != typeid(scene::Pass) ||
            pass->getPhaseID() != g.value(Queue_{}, 7).phaseID ||
            !DirectDevice::pass(*pass, pass->getShaderVariant())) return false;
        for (const auto &[name, view] : g.value(RasterPass_{}, 0).rasterViews) {
            const auto id = pipeline->resourceGraph.find(name);
            const auto &managed = pipeline->resourceGraph.value(ManagedTexture_{}, id);
            if (managed.texture && !DirectDevice::texture(managed.texture.get())) return false;
        }
        return true;
    }

    bool accepts(const NativePipeline &p, const RenderGraph &graph) const noexcept {
        if (!frame || !frame->executing() || &p != pipeline || &graph != &p.renderGraph ||
            !flight.live() || !DirectDevice::acquired(p, *frame) || p.swapchain->getGeneration() != generation ||
            !p.pipelineSceneData || !p.programLibrary ||
            !(postProcess ? forward(p, graph) : builtinPass ? builtin(p, graph) : closed(p, graph))) return false;
        const auto *root = Root::getInstance();
        if (!root || root != frame->root || root->getDevice() != p.device || root->getPipeline() != &p ||
            !root->getMainWindow() || root->getMainWindow()->getSwapchain() != p.swapchain ||
            root->getScenes().size() != 1 || root->getScenes().front() != sceneOwner ||
            !sceneOwner || !scene::SceneInstances::readyForCamera(*sceneOwner)) return false;
        const auto *octree = sceneOwner->getOctree();
        if (octree && octree->isEnabled()) return false;
        const auto &list = root->getCameraList();
        const auto &registered = sceneOwner->getCameras();
        for (const auto &data : graph.scenes) {
            auto *camera = data.camera;
            if (data.scene != sceneOwner || !camera || std::find(list.begin(), list.end(), camera) == list.end() ||
                std::find(registered.begin(), registered.end(), camera) == registered.end() ||
                camera->getScene() != sceneOwner || !camera->getNode() ||
                camera->getWindow() != root->getMainWindow()) return false;
        }
        return true;
    }

    // Classification must not demand a sorting Transform or resources
    // from an object which no camera/phase actually consumes.
    static bool classify(const scene::Model &model, bool &unsupported, bool lights, bool revoked) noexcept {
        if (typeid(model) != typeid(scene::Model)) {
            unsupported = true;
            return true;
        }
        if (!model.isInited()) return false;
        for (const auto &owned : model.getSubModels()) {
            const auto *sub = owned.get();
            if (!sub || typeid(*sub) != typeid(scene::SubModel) || sub->getOwner() != &model) return false;
            // LightResource may access every local set even with no new lights.
            if (lights && !DirectDevice::set(sub->getDescriptorSet())) return false;
            const auto &passes = sub->getPasses();
            if (!passes) return false;
            for (uint32_t i = 0; i < passes->size(); ++i) {
                const auto *pass = (*passes)[i].get();
                if (!pass || (revoked && !pass->getBlendState())) return false;
                if (typeid(*pass) != typeid(scene::Pass) || pass->getBatchingScheme() != scene::BatchingSchemes::NONE)
                    unsupported = true;
                // A revoked candidate may have no valid membership list.
                if (revoked && (!DirectDevice::geometry(*sub) || i >= sub->getShaders().size() ||
                                !DirectDevice::pass(*pass, sub->getShader(i)))) return false;
            }
        }
        return true;
    }

    Decision resources(bool revoked = false) const noexcept {
        const bool lights = !pipeline->nativeContext.sceneCulling.lightBoundsCullingResults.empty();
        bool unsupported = false;
        if (builtinPass) {
            if (!windowAttachments()) return Decision::Invalid;
        } else if (postProcess) {
            if (!forwardResources()) return Decision::Invalid;
        } else {
            for (const auto &pass : pipeline->renderGraph.rasterPasses) {
                if (!DirectDevice::outputs(*pipeline, pass)) return Decision::Invalid;
            }
        }
        for (const auto &data : pipeline->renderGraph.data) {
            for (const auto &entry : data.buffers) if (!DirectDevice::buffer(entry.second.get())) return Decision::Invalid;
            for (const auto &entry : data.textures) if (!DirectDevice::texture(entry.second.get())) return Decision::Invalid;
        }
        const auto *sky = pipeline->pipelineSceneData->getSkybox();
        if (sky && sky->isEnabled() && sky->getModel() && !classify(*sky->getModel(), unsupported, false, revoked)) return Decision::Invalid;
        for (const auto &model : sceneOwner->getModels()) {
            if (!model || model->getScene() != sceneOwner || !classify(*model, unsupported, lights, revoked)) return Decision::Invalid;
        }
        return unsupported ? Decision::Legacy : Decision::Ready;
    }

    Decision prepare(NativePipeline &p, const RenderGraph &graph) noexcept {
        frame = ClientCameraFrame::current;
        if (!frame) return scene::instanceTableStartup::clientPaired() ? Decision::Invalid : Decision::Legacy;
        if (!frame->take(static_cast<const PipelineRuntime *>(&p), &graph, graph.num_vertices())) return Decision::Invalid;
        ClientGraph now;
        if (!now.collect(p) || now.bytes != frame->consumerInputs) return Decision::Invalid;
        if (!frame->publication || !frame->acquisition) return Decision::Legacy;
        if (!closed(p, graph)) {
            if (builtin(p, graph)) builtinPass = true;
            else if (forward(p, graph)) postProcess = true;
            else return Decision::Legacy;
        }
        // A synchronous wrapper may use the actor's WSI protection but
        // cannot lend its wrapped resources to the direct camera scanner.
        if (p.device && p.device == gfx::Device::getInstance() &&
            p.device != gfx::CCVKDevice::getInstance() &&
            ClientFlight::acquired.device == gfx::CCVKDevice::getInstance()) return Decision::Legacy;
        if (!frame->executing() || !Root::getInstance() || Root::getInstance() != frame->root ||
            !Root::getInstance()->getMainWindow() || Root::getInstance()->getMainWindow()->getSwapchain() != p.swapchain ||
            !DirectDevice::supported(p)) return Decision::Invalid;
        // Other output classes retain the ordinary renderer, before a
        // single candidate source or GPU view has been borrowed.
        for (const auto &pass : graph.rasterPasses) {
            if (postProcess && &pass == &graph.value(RasterPass_{}, 0)) continue;
            for (const auto &entry : pass.rasterViews) {
                const auto id = p.resourceGraph.find(entry.first);
                if (id == ResourceGraph::null_vertex()) return Decision::Invalid;
                if (builtinPass && entry.second.attachmentType == AttachmentType::DEPTH_STENCIL) {
                    if (!p.resourceGraph.holds<ManagedTexture_>(id) ||
                        p.resourceGraph.getTraits(id).residency != ResourceResidency::MANAGED ||
                        entry.second.storeOp != gfx::StoreOp::DISCARD) return Decision::Legacy;
                    continue;
                }
                if (!p.resourceGraph.holds<Swapchain_>(id) ||
                    (builtinPass && entry.second.storeOp != gfx::StoreOp::STORE)) return Decision::Legacy;
            }
        }
        if (!DirectDevice::acquired(p, *frame) || graph.scenes.empty()) return Decision::Invalid;
        pipeline = &p;
        sceneOwner = graph.scenes.front().scene;
        generation = p.swapchain->getGeneration();
        if (!DirectDevice::idle(p)) return Decision::Invalid;
        if (!sceneOwner) return Decision::Invalid;
        const auto &scenes = Root::getInstance()->getScenes();
        if (scenes.size() != 1) return Decision::Legacy;
        if (scenes.front() != sceneOwner) return Decision::Invalid;
        if (sceneOwner->getOctree() && sceneOwner->getOctree()->isEnabled()) return Decision::Legacy;
        // A sealed, cleared table cannot authorize a candidate. The
        // cameras and any sky remain legal ordinary consumers.
        if (sceneOwner->getModels().empty() && !scene::SceneInstances::readyForCamera(*sceneOwner))
            return Decision::Legacy;
        if (postProcess) {
            const auto &quad = graph.value(Blit_{}, 8);
            if (quad.material->getPasses()->front()->getPhaseID() != graph.value(Queue_{}, 7).phaseID)
                return Decision::Legacy;
            if (!p.programLibrary) return Decision::Invalid;
            const auto &layout = p.programLibrary->layoutGraph;
            const auto stage = layout.locate("post-process");
            const auto input = layout.attributeIndex.find("inputTexture");
            if (stage == LayoutGraphData::null_vertex() || input == layout.attributeIndex.end())
                return Decision::Legacy;
            const auto &sets = layout.getLayout(stage).descriptorSets;
            const auto set = sets.find(UpdateFrequency::PER_PASS);
            if (set == sets.end()) return Decision::Legacy;
            const auto &bindings = set->second.descriptorSetLayoutData.bindingMap;
            const auto found = bindings.find(input->second);
            if (found == bindings.end()) return Decision::Legacy;
            frame->quadBinding = found->second;
            frame->needsQuad = true;
        }
        flight.open();
        if (!accepts(p, graph)) return Decision::Invalid;
        const auto decision = resources();
        if (decision == Decision::Legacy) flight.dismiss();
        return decision;
    }
};
} // namespace clientCamera
} // namespace cc::render
#endif

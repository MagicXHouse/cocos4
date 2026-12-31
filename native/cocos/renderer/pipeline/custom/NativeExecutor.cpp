/****************************************************************************
 Copyright (c) 2022-2023 Xiamen Yaji Software Co., Ltd.

 https://www.cocos.com/

 Permission is hereby granted, free of charge, to any person obtaining a copy
 of this software and associated documentation files (the "Software"), to deal
 in the Software without restriction, including without limitation the rights to
 use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
 of the Software, and to permit persons to whom the Software is furnished to do so,
 subject to the following conditions:

 The above copyright notice and this permission notice shall be included in
 all copies or substantial portions of the Software.

 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 THE SOFTWARE.
****************************************************************************/

#include <algorithm>
#include "FGDispatcherTypes.h"
#include "NativeBuiltinUtils.h"
#include "NativeExecutorRenderGraph.h"
#include "NativePipelineTypes.h"
#include "PrivateTypes.h"
#include "RenderGraphTypes.h"
#include "cocos/base/GraphDFS.h"
#include "cocos/base/GraphView.h"
#include "cocos/renderer/gfx-base/GFXDef-common.h"
#include "cocos/renderer/gfx-base/GFXDevice.h"
#include "cocos/renderer/pipeline/Define.h"
#include "cocos/renderer/pipeline/InstancedBuffer.h"
#include "cocos/renderer/pipeline/PipelineSceneData.h"
#include "cocos/renderer/pipeline/PipelineStateManager.h"
#include "cocos/scene/Model.h"
#include "cocos/scene/Octree.h"
#include "cocos/scene/Pass.h"
#include "cocos/scene/RenderScene.h"
#include "cocos/scene/Skybox.h"
#include "details/GslUtils.h"
#include "base/RenderInstanceTableConfig.h"
#if CC_USE_RENDER_INSTANCE_TABLE
#include "scene/instance-table/CameraAdmission.h"
#include "scene/instance-table/InstanceTableStartup.h"
#include "ClientCameraSource.h"
#if defined(CC_SERVER_MODE)
#include "cocos/renderer/gfx-empty/EmptyDevice.h"
#include "cocos/renderer/gfx-empty/EmptyCommandBuffer.h"
#include "cocos/renderer/gfx-empty/EmptyDescriptorSet.h"
#include "cocos/renderer/gfx-empty/EmptyInputAssembler.h"
#include "cocos/renderer/gfx-empty/EmptyQueue.h"
#include "cocos/renderer/gfx-empty/EmptyShader.h"
#include "cocos/renderer/gfx-empty/EmptyTexture.h"
#include "core/Root.h"
#include "NativeRenderGraphUtils.h"
#include "scene/instance-table/SceneInstances.h"
#endif
#endif
#if CC_USE_RENDER_INSTANCE_TABLE && CC_USE_RENDER_BASELINE
#include <cstdio>
#include "render-baseline/BaselineRecorder.h"
#endif

namespace cc {

namespace render {

namespace {

void clear(gfx::RenderPassInfo& info) {
    info.colorAttachments.clear();
    info.depthStencilAttachment = {};
    info.depthStencilResolveAttachment = {};
    info.subpasses.clear();
    info.dependencies.clear();
}

uint8_t getRasterViewPassInputSlot(const RasterView& view) {
    std::ignore = view;
    CC_EXPECTS(false); // not implemented yet
    return 0;
}

uint8_t getRasterViewPassOutputSlot(const RasterView& view) {
    std::ignore = view;
    CC_EXPECTS(false); // not implemented yet
    return 0;
}

uint32_t getRasterPassInputCount(const RasterPass& pass) {
    uint32_t numInputs = 0;
    for (const auto& [name, view] : pass.rasterViews) {
        if (view.accessType == AccessType::READ || view.accessType == AccessType::READ_WRITE) {
            ++numInputs;
        }
    }
    return numInputs;
}

uint32_t getRasterPassOutputCount(const RasterPass& pass) {
    uint32_t numOutputs = 0;
    for (const auto& [name, view] : pass.rasterViews) {
        if (view.attachmentType != AttachmentType::RENDER_TARGET) {
            continue;
        }
        if (view.accessType == AccessType::READ_WRITE || view.accessType == AccessType::WRITE) {
            ++numOutputs;
        }
    }
    return numOutputs;
}

uint32_t getRasterPassResolveCount(const RasterPass& pass) {
    std::ignore = pass;
    return 0;
}

uint32_t getRasterPassPreserveCount(const RasterPass& pass) {
    std::ignore = pass;
    return 0;
}

gfx::GeneralBarrier* getGeneralBarrier(gfx::Device* device, const RasterView& view) {
    if (view.accessType != AccessType::WRITE) { // Input
        return device->getGeneralBarrier({
            gfx::AccessFlagBit::COLOR_ATTACHMENT_READ,
            gfx::AccessFlagBit::COLOR_ATTACHMENT_READ,
        });
    }

    if (view.accessType != AccessType::READ) { // Output
        auto accessFlagBit = view.attachmentType == AttachmentType::RENDER_TARGET
                                 ? gfx::AccessFlagBit::COLOR_ATTACHMENT_WRITE
                                 : gfx::AccessFlagBit::DEPTH_STENCIL_ATTACHMENT_WRITE;
        return device->getGeneralBarrier({accessFlagBit, accessFlagBit});
    }
    return nullptr;
}

ResourceGraph::vertex_descriptor getResourceID(const ccstd::pmr::string& name, const FrameGraphDispatcher& fgd) {
    return fgd.realResourceID(name);
}

PersistentRenderPassAndFramebuffer createPersistentRenderPassAndFramebuffer(
    RenderGraphVisitorContext& ctx, const RasterPass& pass,
    boost::container::pmr::memory_resource* /*scratch*/) {
    auto& resg = ctx.resourceGraph;

    PersistentRenderPassAndFramebuffer data(pass.get_allocator());
    auto [rpInfo, fbInfo, clearColors, clearDepth, clearStencil] = ctx.fgd.getRenderPassAndFrameBuffer(ctx.currentInFlightPassID, resg);

    // CC_ENSURES(rpInfo.colorAttachments.size() == data.clearColors.size());
    CC_ENSURES(rpInfo.colorAttachments.size() == fbInfo.colorTextures.size());

    data.clearColors = std::move(clearColors);
    data.clearDepth = clearDepth;
    data.clearStencil = clearStencil;
    data.renderPass = ctx.device->createRenderPass(rpInfo);
    fbInfo.renderPass = data.renderPass;
    data.framebuffer = ctx.device->createFramebuffer(fbInfo);

    return data;
}

PersistentRenderPassAndFramebuffer& fetchOrCreateFramebuffer(
    RenderGraphVisitorContext& ctx, const RasterPass& pass,
    boost::container::pmr::memory_resource* scratch) {
    auto iter = ctx.resourceGraph.renderPasses.find(pass);
    if (iter == ctx.resourceGraph.renderPasses.end()) {
        bool added = false;
        std::tie(iter, added) = ctx.resourceGraph.renderPasses.emplace(
            pass, createPersistentRenderPassAndFramebuffer(ctx, pass, scratch));
        CC_ENSURES(added);
    }
    return iter->second;
}

void bindDescValue(gfx::DescriptorSet& desc, uint32_t binding, gfx::Buffer* value) {
    desc.bindBuffer(binding, value);
}

void bindDescValue(gfx::DescriptorSet& desc, uint32_t binding, gfx::Texture* value) {
    desc.bindTexture(binding, value);
}

void bindDescValue(gfx::DescriptorSet& desc, uint32_t binding, gfx::Sampler* value) {
    desc.bindSampler(binding, value);
}

template <class T>
void bindGlobalDesc(gfx::DescriptorSet& desc, uint32_t binding, T* value) {
    bindDescValue(desc, binding, value);
}

uint32_t getDescBinding(uint32_t descId, const DescriptorSetData& descData) {
    const auto& layoutData = descData;
    // find descriptor binding
    for (const auto& block : layoutData.descriptorSetLayoutData.descriptorBlocks) {
        for (uint32_t i = 0; i != block.descriptors.size(); ++i) {
            if (descId == block.descriptors[i].descriptorID.value) {
                return block.offset + i;
            }
        }
    }
    return 0xFFFFFFFF;
}

void updateGlobal(
    RenderGraphVisitorContext& ctx,
    DescriptorSetData& descriptorSetData,
    const RenderData& data,
    bool isUpdate = false) {
    const auto& constants = data.constants;
    const auto& samplers = data.samplers;
    const auto& textures = data.textures;
    auto& device = *ctx.device;
    auto& descriptorSet = *descriptorSetData.descriptorSet;
    for (const auto& [key, value] : constants) {
        const auto bindId = getDescBinding(key, descriptorSetData);
        if (bindId == INVALID_ID) {
            continue;
        }
        auto* buffer = descriptorSet.getBuffer(bindId);
        bool haveBuff = true;
        if (!buffer && !isUpdate) {
            gfx::BufferInfo info{
                gfx::BufferUsageBit::UNIFORM | gfx::BufferUsageBit::TRANSFER_DST,
                gfx::MemoryUsageBit::HOST | gfx::MemoryUsageBit::DEVICE,
                static_cast<uint32_t>(value.size()),
                static_cast<uint32_t>(value.size())};
            buffer = device.createBuffer(info);
            haveBuff = false;
        }
        CC_ENSURES(buffer);
        if (isUpdate) {
            buffer->update(value.data());
        }
        if (!haveBuff) {
            bindGlobalDesc(descriptorSet, bindId, buffer);
        }
    }
    for (const auto& [key, value] : textures) {
        const auto bindId = getDescBinding(key, descriptorSetData);
        if (bindId == INVALID_ID) {
            continue;
        }
        auto* tex = descriptorSet.getTexture(bindId);
        if (!tex || isUpdate) {
            bindGlobalDesc(descriptorSet, bindId, value.get());
        }
    }
    for (const auto& [key, value] : samplers) {
        const auto bindId = getDescBinding(key, descriptorSetData);
        if (bindId == INVALID_ID) {
            continue;
        }
        auto* sampler = descriptorSet.getSampler(bindId);
        if (!sampler || isUpdate) {
            bindGlobalDesc(descriptorSet, bindId, value);
        }
    }
}

void submitUICommands(
    gfx::RenderPass* renderPass,
    uint32_t phaseLayoutID,
    const scene::Camera* camera,
    gfx::CommandBuffer* cmdBuff) {
    const auto cameraVisFlags = camera->getVisibility();
    const auto& batches = camera->getScene()->getBatches();
    for (auto* batch : batches) {
        if (!(cameraVisFlags & batch->getVisFlags())) {
            continue;
        }
        const auto& passes = batch->getPasses();
        for (size_t i = 0; i < batch->getShaders().size(); ++i) {
            const scene::Pass* pass = passes[i];
            if (pass->getPhaseID() != phaseLayoutID) {
                continue;
            }
            auto* shader = batch->getShaders()[i];
            auto* inputAssembler = batch->getInputAssembler();
            auto* ds = batch->getDescriptorSet();
            auto* pso = pipeline::PipelineStateManager::getOrCreatePipelineState(
                pass, shader, inputAssembler, renderPass);
            cmdBuff->bindPipelineState(pso);
            cmdBuff->bindDescriptorSet(
                static_cast<uint32_t>(pipeline::SetIndex::MATERIAL),
                pass->getDescriptorSet());
            cmdBuff->bindInputAssembler(inputAssembler);
            cmdBuff->bindDescriptorSet(
                static_cast<uint32_t>(pipeline::SetIndex::LOCAL), ds);
            cmdBuff->draw(batch->getDrawInfo());
        }
    }
}

void submitProfilerCommands(
    RenderGraphVisitorContext& ctx,
    RenderGraph::vertex_descriptor sceneId) {
    CC_EXPECTS(!ctx.passShowStatistics.empty());
    if (!ctx.passShowStatistics.back()) {
        // profiler is disabled
        return;
    }

    const auto* profiler = ctx.ppl->getProfiler();
    if (!profiler || !profiler->isEnabled()) {
        return;
    }
    const auto& rg = ctx.g;

    const auto passId = rg.getPassID(sceneId);
    CC_ENSURES(rg.holds<RasterPass_>(passId));
    const auto& rasterPass = rg.value(RasterPass_{}, passId);

    auto* renderPass = ctx.currentPass;
    auto* cmdBuff = ctx.cmdBuff;
    const auto& submodel = profiler->getSubModels()[0];
    auto* pass = submodel->getPass(0);
    auto* ia = submodel->getInputAssembler();
    auto* pso = pipeline::PipelineStateManager::getOrCreatePipelineState(
        pass, submodel->getShader(0), ia, renderPass);

    // profiler pass
    gfx::Viewport profilerViewport{};
    gfx::Rect profilerScissor{};
    profilerViewport.width = profilerScissor.width = rasterPass.width;
    profilerViewport.height = profilerScissor.height = rasterPass.height;
    cmdBuff->setViewport(profilerViewport);
    cmdBuff->setScissor(profilerScissor);
    cmdBuff->bindPipelineState(pso);
    cmdBuff->bindDescriptorSet(static_cast<uint32_t>(pipeline::SetIndex::MATERIAL), pass->getDescriptorSet());
    cmdBuff->bindDescriptorSet(static_cast<uint32_t>(pipeline::SetIndex::LOCAL), submodel->getDescriptorSet());
    cmdBuff->bindInputAssembler(ia);
    cmdBuff->draw(ia);
}

struct RenderGraphVisitor : graph::DefaultDfsVisitor {
    void submitBarriers(const std::vector<Barrier>& barriers) const {
        auto& resg = ctx.resourceGraph;
        auto sz = barriers.size();
        ccstd::pmr::vector<const gfx::Buffer*> buffers(ctx.scratch);
        ccstd::pmr::vector<const gfx::BufferBarrier*> bufferBarriers(ctx.scratch);
        ccstd::pmr::vector<const gfx::Texture*> textures(ctx.scratch);
        ccstd::pmr::vector<const gfx::TextureBarrier*> textureBarriers(ctx.scratch);
        buffers.reserve(sz);
        bufferBarriers.reserve(sz);
        textures.reserve(sz);
        textureBarriers.reserve(sz);
        for (const auto& barrier : barriers) {
            const auto resID = barrier.resourceID;
            const auto& desc = resg.getDesc(resID);
            switch (desc.dimension) {
                case ResourceDimension::BUFFER: {
                    auto* buffer = resg.getBuffer(resID);
                    const auto* bufferBarrier = static_cast<gfx::BufferBarrier*>(barrier.barrier);
                    buffers.emplace_back(buffer);
                    bufferBarriers.emplace_back(bufferBarrier);
                    break;
                }
                case ResourceDimension::TEXTURE1D:
                case ResourceDimension::TEXTURE2D:
                case ResourceDimension::TEXTURE3D:
                default: {
                    auto* texture = resg.getTexture(resID);
                    const auto* textureBarrier = static_cast<gfx::TextureBarrier*>(barrier.barrier);
                    textures.emplace_back(texture);
                    textureBarriers.emplace_back(textureBarrier);
                    break;
                }
            }
        }

        CC_EXPECTS(buffers.size() == bufferBarriers.size());
        CC_EXPECTS(textures.size() == textureBarriers.size());

        ctx.cmdBuff->pipelineBarrier(
            nullptr,
            bufferBarriers.data(), buffers.data(), static_cast<uint32_t>(bufferBarriers.size()),
            textureBarriers.data(), textures.data(), static_cast<uint32_t>(textureBarriers.size()));
    }
    void frontBarriers(RenderGraph::vertex_descriptor vertID) const {
        const auto& barrier = ctx.fgd.getBarrier(vertID);
        if (!barrier.frontBarriers.empty()) {
            submitBarriers(barrier.frontBarriers);
        }
    }
    void rearBarriers(RenderGraph::vertex_descriptor vertID) const {
        const auto& barrier = ctx.fgd.getBarrier(vertID);
        if (!barrier.rearBarriers.empty()) {
            submitBarriers(barrier.rearBarriers);
        }
    }
    void tryBindPassDescriptorSet(RenderGraph::vertex_descriptor nodeId) const {
        const DescriptorSetKey key{nodeId, UpdateFrequency::PER_PASS};
        auto iter = ctx.ppl->nativeContext.graphNodeDescriptorSets.find(key);
        if (iter != ctx.ppl->nativeContext.graphNodeDescriptorSets.end()) {
            auto* passSet = iter->second;
            CC_EXPECTS(passSet);
            ctx.cmdBuff->bindDescriptorSet(
                static_cast<uint32_t>(pipeline::SetIndex::GLOBAL),
                passSet);
        }
    }
    void tryBindQueueDescriptorSets(RenderGraph::vertex_descriptor queueId) const {
        const DescriptorSetKey key{queueId, UpdateFrequency::PER_PHASE};
        auto iter = ctx.ppl->nativeContext.graphNodeDescriptorSets.find(key);
        if (iter != ctx.ppl->nativeContext.graphNodeDescriptorSets.end()) {
            auto* phaseSet = iter->second;
            CC_EXPECTS(phaseSet);
            static_assert(static_cast<uint32_t>(pipeline::SetIndex::COUNT) == 3);
            ctx.cmdBuff->bindDescriptorSet(
                static_cast<uint32_t>(pipeline::SetIndex::COUNT),
                phaseSet);
        }
    }
    void begin(const RasterPass& pass, RenderGraph::vertex_descriptor vertID) const {
        const auto& renderData = ctx.g.getData(vertID);
        if (!renderData.custom.empty()) {
            const auto& passes = ctx.ppl->custom.renderPasses;
            auto iter = passes.find(renderData.custom);
            if (iter != passes.end()) {
                iter->second->beginRenderPass(ctx.customContext, vertID);
                return;
            }
        }

        // viewport
        auto vp = pass.viewport;
        if (vp.width == 0 && vp.height == 0) {
            vp.width = pass.width;
            vp.height = pass.height;
        }
        // scissor
        gfx::Rect scissor{vp.left, vp.top, vp.width, vp.height};
        // Do not across framebuffer boundary, otherwise vulkan will be device lost.
        scissor.x = std::max(scissor.x, 0);
        scissor.y = std::max(scissor.y, 0);
        scissor.width = std::min(scissor.width, pass.width - scissor.x);
        scissor.height = std::min(scissor.height, pass.height - scissor.y);

        // render pass
        {
            ctx.currentInFlightPassID = vertID;
            auto& res = fetchOrCreateFramebuffer(ctx, pass, ctx.scratch);
            const auto& data = res;
            auto* cmdBuff = ctx.cmdBuff;
            cmdBuff->beginRenderPass(
                data.renderPass.get(),
                data.framebuffer.get(),
                scissor, data.clearColors.data(),
                data.clearDepth, data.clearStencil);
            ctx.currentPass = data.renderPass.get();
        }

        // Set viewport
        {
            ctx.cmdBuff->setViewport(vp);
            ctx.viewportStack.emplace_back(vp);
        }

        // PerPass DescriptorSet
#if CC_USE_RENDER_INSTANCE_TABLE && (defined(CC_SERVER_MODE) || CC_S3_DIRECT_CLIENT)
        if (CameraAdmission::intact(ctx.context.sceneCulling))
#endif
        tryBindPassDescriptorSet(vertID);

        // Statistics
        CC_EXPECTS(ctx.passShowStatistics.empty());
        ctx.passShowStatistics.emplace_back(pass.showStatistics);
    }
    void begin(const RasterSubpass& subpass, RenderGraph::vertex_descriptor vertID) const { // NOLINT(readability-convert-member-functions-to-static)
#if CC_DEBUG
        ctx.cmdBuff->insertMarker(makeMarkerInfo(ctx.g.getName(vertID).c_str(), RASTER_COLOR));
#endif

        const auto& renderData = ctx.g.getData(vertID);
        if (!renderData.custom.empty()) {
            const auto& subpasses = ctx.ppl->custom.renderSubpasses;
            auto iter = subpasses.find(renderData.custom);
            if (iter != subpasses.end()) {
                iter->second->beginRenderSubpass(ctx.customContext, vertID);
                return;
            }
        }

        // PerPass DescriptorSet
        if (subpass.subpassID) {
            ctx.cmdBuff->nextSubpass();
        }
        tryBindPassDescriptorSet(vertID);
        ctx.subpassIndex = subpass.subpassID;

        // Statistics
        CC_EXPECTS(ctx.passShowStatistics.size() == 1);
        ctx.passShowStatistics.emplace_back(subpass.showStatistics);
    }
    void begin(const ComputeSubpass& subpass, RenderGraph::vertex_descriptor vertID) const { // NOLINT(readability-convert-member-functions-to-static)
        const auto& renderData = ctx.g.getData(vertID);
        if (!renderData.custom.empty()) {
            const auto& subpasses = ctx.ppl->custom.computeSubpasses;
            auto iter = subpasses.find(renderData.custom);
            if (iter != subpasses.end()) {
                iter->second->beginComputeSubpass(ctx.customContext, vertID);
                return;
            }
        }

        std::ignore = subpass;
        std::ignore = vertID;
        // noop
    }
    void begin(const ComputePass& pass, RenderGraph::vertex_descriptor vertID) const { // NOLINT(readability-convert-member-functions-to-static)
#if CC_DEBUG
        ctx.cmdBuff->beginMarker(makeMarkerInfo(ctx.g.getName(vertID).c_str(), COMPUTE_COLOR));
#endif

        const auto& renderData = ctx.g.getData(vertID);
        if (!renderData.custom.empty()) {
            const auto& passes = ctx.ppl->custom.computePasses;
            auto iter = passes.find(renderData.custom);
            if (iter != passes.end()) {
                iter->second->beginComputePass(ctx.customContext, vertID);
                return;
            }
        }

        std::ignore = pass;
        std::ignore = vertID;
        for (const auto& [name, views] : pass.computeViews) {
            for (const auto& view : views) {
                if (view.clearFlags != gfx::ClearFlags::NONE) {
                    // clear resources
                }
            }
        }
        tryBindPassDescriptorSet(vertID);
    }
    void begin(const ResolvePass& pass, RenderGraph::vertex_descriptor vertID) const { // NOLINT(readability-convert-member-functions-to-static)
        std::ignore = pass;
        std::ignore = vertID;
        for (const auto& copy : pass.resolvePairs) {
            // TODO(zhenglong.zhou): resolve
        }
    }
    void copyTexture(
        const CopyPair& copy,
        ResourceGraph::vertex_descriptor srcID,
        ResourceGraph::vertex_descriptor dstID) const {
        auto& resg = ctx.resourceGraph;

        gfx::Texture* srcTexture = resg.getTexture(srcID);
        gfx::Texture* dstTexture = resg.getTexture(dstID);
        CC_ENSURES(srcTexture);
        CC_ENSURES(dstTexture);
        if (!srcTexture || !dstTexture) {
            return;
        }

        const auto& srcInfo = srcTexture->getInfo();
        const auto& dstInfo = dstTexture->getInfo();
        CC_ENSURES(srcInfo.width == dstInfo.width);
        CC_ENSURES(srcInfo.height == dstInfo.height);
        CC_ENSURES(srcInfo.depth == dstInfo.depth);
        CC_ENSURES(srcInfo.levelCount == dstInfo.levelCount);

        const uint32_t mipLevels = std::min(
            copy.mipLevels,
            srcTexture->getInfo().levelCount);

        std::vector<gfx::TextureCopy> copyInfos(mipLevels, gfx::TextureCopy{});

        for (uint32_t i = 0; i < mipLevels; ++i) {
            auto& copyInfo = copyInfos[i];
            copyInfo.srcSubres.mipLevel = copy.sourceMostDetailedMip + i;
            copyInfo.srcSubres.baseArrayLayer = copy.sourceFirstSlice;
            copyInfo.srcSubres.layerCount = copy.numSlices;

            copyInfo.dstSubres.mipLevel = copy.targetMostDetailedMip + i;
            copyInfo.dstSubres.baseArrayLayer = copy.targetFirstSlice;
            copyInfo.dstSubres.layerCount = copy.numSlices;

            copyInfo.srcOffset = {0, 0, 0};
            copyInfo.dstOffset = {0, 0, 0};
            copyInfo.extent = {srcInfo.width, srcInfo.height, srcInfo.depth};
        }

        ctx.cmdBuff->copyTexture(srcTexture, dstTexture, copyInfos.data(), static_cast<uint32_t>(copyInfos.size()));
    }
    void copyBuffer( // NOLINT(readability-convert-member-functions-to-static)
        const CopyPair& copy,
        ResourceGraph::vertex_descriptor srcID,
        ResourceGraph::vertex_descriptor dstID) const {
        // TODO(zhouzhenglong): add impl
        std::ignore = copy;
        std::ignore = srcID;
        std::ignore = dstID;
    }
    void uploadTexture( // NOLINT(readability-convert-member-functions-to-static)
        const UploadPair& upload,
        ResourceGraph::vertex_descriptor dstID) const {
        // TODO(zhouzhenglong): add impl
        std::ignore = upload;
        std::ignore = dstID;
    }
    void uploadBuffer(
        const UploadPair& upload,
        ResourceGraph::vertex_descriptor dstID) const {
        auto& resg = ctx.resourceGraph;
        gfx::Buffer* dstBuffer = resg.getBuffer(dstID);
        CC_ENSURES(dstBuffer);
        if (!dstBuffer) {
            return;
        }
        ctx.cmdBuff->updateBuffer(dstBuffer, upload.source.data(), static_cast<uint32_t>(upload.source.size()));
    }
    void begin(const CopyPass& pass, RenderGraph::vertex_descriptor vertID) const {
        std::ignore = pass;
        std::ignore = vertID;
        auto& resg = ctx.resourceGraph;

        // currently, only texture to texture supported.
        for (const auto& copy : pass.copyPairs) {
            auto srcID = resg.find(copy.source);
            auto dstID = resg.find(copy.target);
            CC_ENSURES(srcID != ResourceGraph::null_vertex());
            CC_ENSURES(dstID != ResourceGraph::null_vertex());
            if (srcID == ResourceGraph::null_vertex() || dstID == ResourceGraph::null_vertex()) {
                continue;
            }
            const bool sourceIsTexture = resg.isTexture(srcID);
            const bool targetIsTexture = resg.isTexture(dstID);
            CC_ENSURES(sourceIsTexture == targetIsTexture);
            if (sourceIsTexture != targetIsTexture) {
                continue;
            }
            if (targetIsTexture) {
                copyTexture(copy, srcID, dstID);
            } else {
                copyBuffer(copy, srcID, dstID);
            }
        }
        // copy from cpu
        for (const auto& upload : pass.uploadPairs) {
            auto dstID = resg.find(upload.target);
            CC_ENSURES(dstID != ResourceGraph::null_vertex());
            if (dstID == ResourceGraph::null_vertex()) {
                continue;
            }
            const bool targetIsTexture = resg.isTexture(dstID);
            if (targetIsTexture) {
                uploadTexture(upload, dstID);
            } else {
                uploadBuffer(upload, dstID);
            }
        }
    }
    void begin(const MovePass& pass, RenderGraph::vertex_descriptor vertID) const { // NOLINT(readability-convert-member-functions-to-static)
        std::ignore = pass;
        std::ignore = vertID;
        // if fully optimized, move pass should have been removed from graph
        // here we just do copy
        for (const auto& copy : pass.movePairs) {
        }
    }
    void begin(const RaytracePass& pass, RenderGraph::vertex_descriptor vertID) const { // NOLINT(readability-convert-member-functions-to-static)
        std::ignore = pass;
        std::ignore = vertID;
        // not implemented yet
        CC_EXPECTS(false);
    }
    void begin(const RenderQueue& queue, RenderGraph::vertex_descriptor vertID) const { // NOLINT(readability-convert-member-functions-to-static)
#if CC_DEBUG
        ctx.cmdBuff->beginMarker(makeMarkerInfo(ctx.g.getName(vertID).c_str(), RENDER_QUEUE_COLOR));
#endif

        const auto& renderData = ctx.g.getData(vertID);
        if (!renderData.custom.empty()) {
            const auto& queues = ctx.ppl->custom.renderQueues;
            auto iter = queues.find(renderData.custom);
            if (iter != queues.end()) {
                iter->second->beginRenderQueue(ctx.customContext, vertID);
                return;
            }
        }

        if (queue.viewport.width != 0 && queue.viewport.height != 0) {
            ctx.cmdBuff->setViewport(queue.viewport);
            ctx.viewportStack.emplace_back(queue.viewport);
        } else {
            ctx.viewportStack.emplace_back();
        }
#if CC_USE_RENDER_INSTANCE_TABLE && (defined(CC_SERVER_MODE) || CC_S3_DIRECT_CLIENT)
        if (!CameraAdmission::intact(ctx.context.sceneCulling)) return;
#endif
        tryBindPassDescriptorSet(vertID);
        tryBindQueueDescriptorSets(vertID);
    }
    void begin(const SceneData& sceneData, RenderGraph::vertex_descriptor sceneID) const { // NOLINT(readability-convert-member-functions-to-static)
#if CC_USE_RENDER_INSTANCE_TABLE && (defined(CC_SERVER_MODE) || CC_S3_DIRECT_CLIENT)
        if (!CameraAdmission::intact(ctx.context.sceneCulling)) return;
#endif
        const auto* const camera = sceneData.camera;
        CC_EXPECTS(camera);

        tryBindPassDescriptorSet(sceneID);
        tryBindQueueDescriptorSets(sceneID);

#if CC_USE_RENDER_INSTANCE_TABLE && (defined(CC_SERVER_MODE) || CC_S3_DIRECT_CLIENT)
        if (!CameraAdmission::intact(ctx.context.sceneCulling)) return;
#endif
        const auto* scene = camera->getScene();
        const auto& queueDesc = ctx.context.sceneCulling.renderQueueQueryIndex.at(sceneID);
        const auto& queue = ctx.context.sceneCulling.renderQueues[queueDesc.renderQueueTarget.value];

#if CC_USE_RENDER_INSTANCE_TABLE && CC_USE_RENDER_BASELINE
        // Count a completed call even if it lost admission before the trace.
        const bool traceConsumption = CameraAdmission::consuming(ctx.context.sceneCulling) &&
            (CameraAdmission::report(ctx.context.sceneCulling) ||
             cc::scene::instanceTableStartup::status().state == cc::scene::instanceTableStartup::State::Verify ||
             cc::scene::instanceTableStartup::status().state == cc::scene::instanceTableStartup::State::Candidate) &&
            baseline::isCorrectnessEnabled();
#endif
        queue.recordCommands(
            ctx.cmdBuff, ctx.currentPass, ctx.subpassIndex, sceneData.flags);
#if CC_USE_RENDER_INSTANCE_TABLE && CC_USE_RENDER_BASELINE
        if (traceConsumption) {
            std::fprintf(stderr, "S3 consume %llu %u %u %u %u %u\n",
                         static_cast<unsigned long long>(ctx.context.nextFenceValue), sceneID,
                         queueDesc.frustumCulledResultID.value, queueDesc.lightBoundsCulledResultID.value,
                         queueDesc.renderQueueTarget.value, unsigned(sceneData.flags));
        }
#endif
#if CC_USE_RENDER_INSTANCE_TABLE
#if CC_S3_DIRECT_CLIENT
        if (ClientFlight::imageSerial) ClientFlight::outcome = ClientFlight::Outcome::Prefix;
#endif
        if (auto *report = CameraAdmission::report(ctx.context.sceneCulling)) ++report->recordings;
        if (!CameraAdmission::intact(ctx.context.sceneCulling)) return;
#endif

#if CC_USE_GEOMETRY_RENDERER
        const auto& renderData = ctx.g.getData(sceneID);
        if (!renderData.custom.empty()) {
            const auto& commands = ctx.ppl->custom.renderCommands;
            auto iter = commands.find(renderData.custom);
            if (iter != commands.end()) {
                ctx.customContext.currentRenderPass = ctx.currentPass;
                iter->second->beginRenderCommand(ctx.customContext, sceneID);
            }
        }
#endif

        if (any(sceneData.flags & SceneFlags::REFLECTION_PROBE)) {
            queue.probeQueue.removeMacro();
        }
    }

    void draw3D(const Blit& blit) const {
        if (blit.models.empty()) {
            return;
        }
        auto* cmdBuff = ctx.cmdBuff;
        auto* renderPass = ctx.currentPass;
        const auto subpassIndex = ctx.subpassIndex;

        for (const auto& model : blit.models) {
            for (const auto& subModel : model->getSubModels()) {
                auto* inputAssembler = subModel->getInputAssembler();
                const auto& passes = *(subModel->getPasses());
                for (uint32_t passIdx = 0; passIdx < passes.size(); ++passIdx) {
                    const auto& pass = passes[passIdx];
                    auto* shader = subModel->getShader(passIdx);
                    auto* pso = pipeline::PipelineStateManager::getOrCreatePipelineState(
                        pass, shader, inputAssembler, renderPass, subpassIndex);

                    cmdBuff->bindPipelineState(pso);
                    cmdBuff->bindDescriptorSet(pipeline::materialSet, pass->getDescriptorSet());
                    cmdBuff->bindDescriptorSet(pipeline::localSet, subModel->getDescriptorSet());
                    cmdBuff->bindInputAssembler(inputAssembler);
                    cmdBuff->draw(inputAssembler);
                }
            }
        }
    }

    void draw2D(const Blit& blit, RenderGraph::vertex_descriptor sceneID) const {
        const auto queueID = ctx.g.get_parent(sceneID);
        CC_EXPECTS(queueID != RenderGraph::null_vertex());

        const auto& queueData = ctx.g.value(Queue_{}, queueID);
        const auto phaseLayoutID = queueData.phaseID;
        CC_EXPECTS(phaseLayoutID != LayoutGraphData::null_vertex());

        const auto* camera = blit.camera;
        CC_EXPECTS(camera);

        submitUICommands(ctx.currentPass, phaseLayoutID, camera, ctx.cmdBuff);
    }

    void drawBlit(const Blit& blit) const {
#if CC_S3_DIRECT_CLIENT
        if (auto *frame = ClientCameraFrame::current; frame && frame->needsQuad) {
            // The post-process proof fixes the pass, queue and quad vertices.
            // Resolve exactly the last global set bound by their visitors.
            const auto &sets = ctx.ppl->nativeContext.graphNodeDescriptorSets;
            const gfx::DescriptorSet *bound = nullptr;
            for (const auto id : {8U, 7U, 6U}) {
                const auto it = sets.find(DescriptorSetKey{id, UpdateFrequency::PER_PASS});
                if (it == sets.end()) continue;
                bound = it->second;
                break;
            }
            const auto &name = ctx.g.value(RasterPass_{}, 6).computeViews.begin()->first;
            const auto input = ctx.resourceGraph.find(name);
            auto *texture = ctx.resourceGraph.value(ManagedTexture_{}, input).texture.get();
            if (!frame->producerStored || !clientCamera::DirectDevice::sampled(bound, frame->quadBinding, texture)) {
                frame->invalidate();
                return;
            }
        }
#endif
        CC_EXPECTS(blit.material);
        CC_EXPECTS(blit.material->getPasses());
        // get pass
        auto& pass = *blit.material->getPasses()->at(static_cast<size_t>(blit.passID));
        // get shader
        auto *variant = pass.getShaderVariant();
#if CC_S3_DIRECT_CLIENT
        if (!variant && ClientCameraFrame::current) {
            ClientCameraFrame::current->invalidate();
            return;
        }
#endif
        auto& shader = *variant;
        // get pso
        auto* pso = pipeline::PipelineStateManager::getOrCreatePipelineState(
            &pass, &shader, ctx.context.fullscreenQuad.quadIA.get(), ctx.currentPass, ctx.subpassIndex);
        if (!pso) {
#if CC_S3_DIRECT_CLIENT
            if (ClientCameraFrame::current) ClientCameraFrame::current->invalidate();
#endif
            return;
        }
        // execution
        ctx.cmdBuff->bindPipelineState(pso);
        {
            // Try updating material descriptor set
            auto* materialDescriptorSet = pass.getDescriptorSet();
            CC_EXPECTS(materialDescriptorSet);
            materialDescriptorSet->update();
        }
        ctx.cmdBuff->bindDescriptorSet(
            static_cast<uint32_t>(pipeline::SetIndex::MATERIAL), pass.getDescriptorSet());
        ctx.cmdBuff->bindInputAssembler(ctx.context.fullscreenQuad.quadIA.get());
        ctx.cmdBuff->draw(ctx.context.fullscreenQuad.quadIA.get());
#if CC_S3_DIRECT_CLIENT
        if (ClientCameraFrame::current) ClientCameraFrame::current->drewQuad = true;
#endif
    }

    void begin(const Blit& blit, RenderGraph::vertex_descriptor vertID) const {
        tryBindPassDescriptorSet(vertID);
        tryBindQueueDescriptorSets(vertID);
        const auto& renderData = ctx.g.getData(vertID);
        if (!renderData.custom.empty()) {
            const auto& commands = ctx.ppl->custom.renderCommands;
            auto iter = commands.find(renderData.custom);
            if (iter != commands.end()) {
                ctx.customContext.currentRenderPass = ctx.currentPass;
                iter->second->beginRenderCommand(ctx.customContext, vertID);
                return;
            }
        }

        switch (blit.blitType) {
            case BlitType::FULLSCREEN_QUAD:
                drawBlit(blit);
                break;
            case BlitType::DRAW_2D:
                draw2D(blit, vertID);
                break;
            case BlitType::DRAW_PROFILE:
                submitProfilerCommands(ctx, vertID);
                break;
            case BlitType::DRAW_3D:
                draw3D(blit);
                break;
            default:
                CC_EXPECTS(false);
        }
    }
    void begin(const Dispatch& dispatch, RenderGraph::vertex_descriptor vertID) const {
        std::ignore = vertID;
        auto& programLib = *ctx.programLib;
        CC_EXPECTS(dispatch.material);
        CC_EXPECTS(dispatch.material->getPasses());
        // get pass
        auto& pass = *dispatch.material->getPasses()->at(static_cast<size_t>(dispatch.passID));
        // get shader
        auto& shader = *pass.getShaderVariant();
        // get pso
        auto* pso = programLib.getComputePipelineState(
            pass.getDevice(), pass.getPhaseID(), pass.getProgram(), pass.getDefines(), nullptr);
        CC_EXPECTS(pso);
        //        auto* perInstanceSet = ctx.perInstanceDescriptorSets.at(vertID);
        // execution
        ctx.cmdBuff->bindPipelineState(pso);
        ctx.cmdBuff->bindDescriptorSet(
            static_cast<uint32_t>(pipeline::SetIndex::MATERIAL), pass.getDescriptorSet());
        //        ctx.cmdBuff->bindDescriptorSet(
        //            static_cast<uint32_t>(pipeline::SetIndex::LOCAL), perInstanceSet);
        ctx.cmdBuff->dispatch(gfx::DispatchInfo{
            dispatch.threadGroupCountX,
            dispatch.threadGroupCountY,
            dispatch.threadGroupCountZ,
        });
    }
    void begin(const ccstd::pmr::vector<ClearView>& pass, RenderGraph::vertex_descriptor vertID) const {
    }
    void begin(const gfx::Viewport& pass, RenderGraph::vertex_descriptor vertID) const {
    }
    void end(const RasterPass& pass, RenderGraph::vertex_descriptor vertID) const {
        CC_EXPECTS(ctx.viewportStack.size() == 1);

        const auto& renderData = ctx.g.getData(vertID);
        if (!renderData.custom.empty()) {
            const auto& passes = ctx.ppl->custom.renderPasses;
            auto iter = passes.find(renderData.custom);
            if (iter != passes.end()) {
                iter->second->endRenderPass(ctx.customContext, vertID);
                return;
            }
        }

        std::ignore = pass;

        ctx.cmdBuff->endRenderPass();
        ctx.currentPass = nullptr;
        ctx.viewportStack.pop_back();
        CC_ENSURES(ctx.viewportStack.empty());

        // Statistics
        ctx.passShowStatistics.pop_back();
        CC_ENSURES(ctx.passShowStatistics.empty());
    }
    void end(const RasterSubpass& subpass, RenderGraph::vertex_descriptor vertID) const { // NOLINT(readability-convert-member-functions-to-static)
        const auto& renderData = ctx.g.getData(vertID);
        if (!renderData.custom.empty()) {
            const auto& subpasses = ctx.ppl->custom.renderSubpasses;
            auto iter = subpasses.find(renderData.custom);
            if (iter != subpasses.end()) {
                iter->second->endRenderSubpass(ctx.customContext, vertID);
                return;
            }
        }

        std::ignore = subpass;
        std::ignore = vertID;
        ctx.subpassIndex = 0;
        ctx.passShowStatistics.pop_back();
        CC_ENSURES(ctx.passShowStatistics.size() == 1);
    }
    void end(const ComputeSubpass& subpass, RenderGraph::vertex_descriptor vertID) const { // NOLINT(readability-convert-member-functions-to-static)
        const auto& renderData = ctx.g.getData(vertID);
        if (!renderData.custom.empty()) {
            const auto& subpasses = ctx.ppl->custom.computeSubpasses;
            auto iter = subpasses.find(renderData.custom);
            if (iter != subpasses.end()) {
                iter->second->endComputeSubpass(ctx.customContext, vertID);
                return;
            }
        }

        std::ignore = subpass;
        std::ignore = vertID;
        // noop
    }
    void end(const ComputePass& pass, RenderGraph::vertex_descriptor vertID) const {
        const auto& renderData = ctx.g.getData(vertID);
        if (!renderData.custom.empty()) {
            const auto& passes = ctx.ppl->custom.computePasses;
            auto iter = passes.find(renderData.custom);
            if (iter != passes.end()) {
                iter->second->endComputePass(ctx.customContext, vertID);
                return;
            }
        }
#if CC_DEBUG
        ctx.cmdBuff->endMarker();
#endif
        std::ignore = pass;
    }
    void end(const ResolvePass& pass, RenderGraph::vertex_descriptor vertID) const {
    }
    void end(const CopyPass& pass, RenderGraph::vertex_descriptor vertID) const {
    }
    void end(const MovePass& pass, RenderGraph::vertex_descriptor vertID) const {
    }
    void end(const RaytracePass& pass, RenderGraph::vertex_descriptor vertID) const { // NOLINT(readability-convert-member-functions-to-static)
        std::ignore = pass;
        std::ignore = vertID;
        // not implemented yet
        CC_EXPECTS(false);
    }
    void end(const RenderQueue& pass, RenderGraph::vertex_descriptor vertID) const {
        const auto& renderData = ctx.g.getData(vertID);
        if (!renderData.custom.empty()) {
            const auto& queues = ctx.ppl->custom.renderQueues;
            auto iter = queues.find(renderData.custom);
            if (iter != queues.end()) {
                iter->second->endRenderQueue(ctx.customContext, vertID);
                return;
            }
        }

        // Revert viewport
        CC_EXPECTS(ctx.viewportStack.size() > 1);
        if (ctx.viewportStack.back()) {
            for (size_t i = ctx.viewportStack.size() - 1; i-- > 0;) {
                const auto& vp = ctx.viewportStack[i];
                if (vp) {
                    ctx.cmdBuff->setViewport(*vp);
                    break;
                }
            }
        }
        ctx.viewportStack.pop_back();

#if CC_DEBUG
        ctx.cmdBuff->endMarker();
#endif
        std::ignore = pass;
    }
    void end(const SceneData& pass, RenderGraph::vertex_descriptor vertID) const {
    }
    void end(const Blit& pass, RenderGraph::vertex_descriptor vertID) const {
        const auto& renderData = ctx.g.getData(vertID);
        if (!renderData.custom.empty()) {
            const auto& commands = ctx.ppl->custom.renderCommands;
            auto iter = commands.find(renderData.custom);
            if (iter != commands.end()) {
                iter->second->endRenderCommand(ctx.customContext, vertID);
                return;
            }
        }
        std::ignore = pass;
    }
    void end(const Dispatch& pass, RenderGraph::vertex_descriptor vertID) const {
    }
    void end(const ccstd::pmr::vector<ClearView>& pass, RenderGraph::vertex_descriptor vertID) const {
    }
    void end(const gfx::Viewport& pass, RenderGraph::vertex_descriptor vertID) const {
    }

    void mountResource(const ccstd::pmr::string& name) const { // NOLINT(misc-no-recursion)
        auto resIter = ctx.fgd.resourceAccessGraph.resourceIndex.find(name);
        if (resIter != ctx.fgd.resourceAccessGraph.resourceIndex.end()) {
            auto resID = resIter->second;
            auto& resg = ctx.resourceGraph;
            resg.mount(ctx.device, resID);
            for (const auto link : resg.child_links(resID)) {
                const auto& subresName = resg.getName(resg.child(link));
                mountResource(subresName);
            }
        }
    }

    void mountResources(const Subpass& pass) const {
        // mount managed resources
        for (const auto& [name, view] : pass.rasterViews) {
            mountResource(name);
        }
        for (const auto& [name, views] : pass.computeViews) {
            mountResource(name);
        }
        for (const auto& resolve : pass.resolvePairs) {
            mountResource(resolve.target);
        }
    }

    void mountResources(const RasterPass& pass) const {
        // mount managed resources
        for (const auto& [name, view] : pass.rasterViews) {
            mountResource(name);
        }
        for (const auto& [name, views] : pass.computeViews) {
            mountResource(name);
        }
        for (const auto& subpass : pass.subpassGraph.subpasses) {
            mountResources(subpass);
        }
    }

    void mountResources(const ComputePass& pass) const {
        auto& resg = ctx.resourceGraph;
        PmrFlatSet<ResourceGraph::vertex_descriptor> mounted(ctx.scratch);
        for (const auto& [name, views] : pass.computeViews) {
            mountResource(name);
        }
    }

    void mountResources(const ComputeSubpass& pass) const {
        auto& resg = ctx.resourceGraph;
        PmrFlatSet<ResourceGraph::vertex_descriptor> mounted(ctx.scratch);
        for (const auto& [name, views] : pass.computeViews) {
            mountResource(name);
        }
    }

    void mountResources(const RaytracePass& pass) const {
        auto& resg = ctx.resourceGraph;
        PmrFlatSet<ResourceGraph::vertex_descriptor> mounted(ctx.scratch);
        for (const auto& [name, views] : pass.computeViews) {
            mountResource(name);
        }
    }

    void mountResources(const ResolvePass& pass) const {
        auto& resg = ctx.resourceGraph;
        PmrFlatSet<ResourceGraph::vertex_descriptor> mounted(ctx.scratch);
        for (const auto& pair : pass.resolvePairs) {
            mountResource(pair.source);
            mountResource(pair.target);
        }
    }

    void mountResources(const CopyPass& pass) const {
        auto& resg = ctx.resourceGraph;
        PmrFlatSet<ResourceGraph::vertex_descriptor> mounted(ctx.scratch);
        for (const auto& pair : pass.copyPairs) {
            mountResource(pair.source);
            mountResource(pair.target);
        }
        for (const auto& pair : pass.uploadPairs) {
            mountResource(pair.target);
        }
    }

    void mountResources(const MovePass& pass) const {
        // not supported yet
    }

    template <class Graph>
    void discoverVertex(RenderGraph::vertex_descriptor vertID, const Graph& /*view*/) const {
        ctx.g.visit_vertex(
            vertID,
            [&](const RasterPass& pass) {
#if CC_DEBUG
                ctx.cmdBuff->beginMarker(makeMarkerInfo(ctx.g.getName(vertID).c_str(), RASTER_COLOR));
#endif
#if CC_S3_DIRECT_CLIENT
                if (mountedWindow != &pass)
#endif
                    mountResources(pass);

                ctx.ppl->prepareDescriptorSets(*ctx.cmdBuff, ctx.fgd, vertID);

                // execute render pass
                frontBarriers(vertID);
                begin(pass, vertID);
            },
            [&](const RasterSubpass& subpass) {
                begin(subpass, vertID);
            },
            [&](const ComputeSubpass& subpass) {
                begin(subpass, vertID);
            },
            [&](const ComputePass& pass) {
                mountResources(pass);

                ctx.ppl->prepareDescriptorSets(*ctx.cmdBuff, ctx.fgd, vertID);

                frontBarriers(vertID);
                begin(pass, vertID);
            },
            [&](const ResolvePass& pass) {
                mountResources(pass);
                frontBarriers(vertID);
                begin(pass, vertID);
            },
            [&](const CopyPass& pass) {
                mountResources(pass);
                frontBarriers(vertID);
                begin(pass, vertID);
            },
            [&](const MovePass& pass) {
                mountResources(pass);
                frontBarriers(vertID);
                begin(pass, vertID);
            },
            [&](const RaytracePass& pass) {
                mountResources(pass);
                frontBarriers(vertID);
                begin(pass, vertID);
            },
            [&](const auto& queue) {
                begin(queue, vertID);
            });
    }

    template <class Graph>
    void finishVertex(RenderGraph::vertex_descriptor vertID, const Graph& /*view*/) const {
        ctx.g.visit_vertex(
            vertID,
            [&](const RasterPass& pass) {
                end(pass, vertID);
#if CC_S3_DIRECT_CLIENT
                // Only visited passes count. A later discard supersedes an
                // earlier store. Never infer execution from vertex order.
                if (auto *frame = ClientCameraFrame::current) {
                    if (frame->needsQuad && vertID == 0) frame->producerStored = true;
                    for (const auto &entry : pass.rasterViews) {
                        if (entry.second.accessType == AccessType::READ) continue;
                        const auto id = ctx.resourceGraph.find(entry.first);
                        if (id == ResourceGraph::null_vertex() || !ctx.resourceGraph.holds<Swapchain_>(id)) continue;
                        const auto &out = ctx.resourceGraph.value(Swapchain_{}, id);
                        if (!out.isDepthStencil && out.swapchain == ctx.ppl->swapchain) {
                            frame->windowStored = entry.second.storeOp == gfx::StoreOp::STORE &&
                                                  ctx.g.getData(vertID).custom.empty();
                        }
                    }
                }
#endif
                rearBarriers(vertID);
#if CC_DEBUG
                ctx.cmdBuff->endMarker();
#endif
            },
            [&](const RasterSubpass& subpass) {
                end(subpass, vertID);
            },
            [&](const ComputeSubpass& subpass) {
                end(subpass, vertID);
            },
            [&](const ComputePass& pass) {
                end(pass, vertID);
                rearBarriers(vertID);
            },
            [&](const ResolvePass& pass) {
                end(pass, vertID);
                rearBarriers(vertID);
            },
            [&](const CopyPass& pass) {
                end(pass, vertID);
                rearBarriers(vertID);
            },
            [&](const MovePass& pass) {
                end(pass, vertID);
                rearBarriers(vertID);
            },
            [&](const RaytracePass& pass) {
                end(pass, vertID);
                rearBarriers(vertID);
            },
            [&](const auto& queue) {
                end(queue, vertID);
            });
    }

    RenderGraphVisitorContext& ctx;
#if CC_S3_DIRECT_CLIENT
    const RasterPass* mountedWindow{};
#endif
};

struct RenderGraphCullVisitor : graph::DefaultDfsVisitor {
    void discoverVertex(RenderGraph::vertex_descriptor vertID, const graph::ReferenceGraphView<RenderGraph>& /*view*/) const {
        validPasses[vertID] = false;
    }
    ccstd::pmr::vector<bool>& validPasses;
};

struct ResourceCleaner {
    explicit ResourceCleaner(ResourceGraph& resourceGraphIn) noexcept
    : resourceGraph(resourceGraphIn),
      prevFenceValue(resourceGraph.nextFenceValue) {
        ++resourceGraph.nextFenceValue;
    }
    ResourceCleaner(const ResourceCleaner&) = delete;
    ResourceCleaner& operator=(const ResourceCleaner&) = delete;
    ~ResourceCleaner() noexcept {
        resourceGraph.unmount(prevFenceValue);
    }

    ResourceGraph& resourceGraph;
    uint64_t prevFenceValue = 0;
};

struct RenderGraphContextCleaner {
    explicit RenderGraphContextCleaner(NativeRenderContext& contextIn) noexcept
    : context(contextIn),
      prevFenceValue(context.nextFenceValue) {
        ++context.nextFenceValue;
        context.clearPreviousResources(prevFenceValue);
        context.sceneCulling.clear();

        // Clear the resource graph index
        // Notice: we do not call `nativeContext.resourceGraphIndex.clear()`.
        // Avoid memory allocation.
        for (auto& [_, index] : context.resourceGraphIndex) {
            index.clear();
        }

        // Notice: we do not call `nativeContext.graphNodeRenderData.clear()`.
        // Avoid memory allocation.
        // TODO(zhouzhenglong): we should use a pool allocator for this map.
        for (auto& [_, data] : context.graphNodeRenderData) {
            data.clear();
            CC_ENSURES(data.hasNoData());
        }

        // Clear the descriptor sets
        context.graphNodeDescriptorSets.clear();
    }
    RenderGraphContextCleaner(const RenderGraphContextCleaner&) = delete;
    RenderGraphContextCleaner& operator=(const RenderGraphContextCleaner&) = delete;
    ~RenderGraphContextCleaner() noexcept = default;
    NativeRenderContext& context;
    uint64_t prevFenceValue = 0;
};

struct CommandSubmitter {
    CommandSubmitter(gfx::Device* deviceIn, const std::vector<gfx::CommandBuffer*>& cmdBuffersIn)
    : device(deviceIn), cmdBuffers(cmdBuffersIn) {
        CC_EXPECTS(cmdBuffers.size() == 1);
        primaryCommandBuffer = cmdBuffers.at(0);
        primaryCommandBuffer->begin();
    }
    CommandSubmitter(const CommandSubmitter&) = delete;
    CommandSubmitter& operator=(const CommandSubmitter&) = delete;
    ~CommandSubmitter() noexcept {
        primaryCommandBuffer->end();
        device->flushCommands(cmdBuffers);
        device->getQueue()->submit(cmdBuffers);
    }
    gfx::Device* device = nullptr;
    const std::vector<gfx::CommandBuffer*>& cmdBuffers;
    gfx::CommandBuffer* primaryCommandBuffer = nullptr;
};

void extendResourceLifetime(const NativeRenderQueue& queue, ResourceGroup& group) {
    // keep instanceBuffers
    for (const auto& batch : queue.opaqueInstancingQueue.sortedBatches) {
        group.instancingBuffers.emplace(batch);
    }
    for (const auto& batch : queue.transparentInstancingQueue.sortedBatches) {
        group.instancingBuffers.emplace(batch);
    }
}

void collectStatistics(const NativePipeline& ppl, PipelineStatistics& stats) {
    // resources
    stats.numRenderPasses = static_cast<uint32_t>(ppl.resourceGraph.renderPasses.size());
    stats.totalManagedTextures = static_cast<uint32_t>(ppl.resourceGraph.managedTextures.size());
    stats.numManagedTextures = 0;
    for (const auto& tex : ppl.resourceGraph.managedTextures) {
        if (tex.texture) {
            ++stats.numManagedTextures;
        }
    }
    // layout graph
    stats.numUploadBuffers = 0;
    stats.numUploadBufferViews = 0;
    stats.numFreeUploadBuffers = 0;
    stats.numFreeUploadBufferViews = 0;
    stats.numDescriptorSets = 0;
    stats.numFreeDescriptorSets = 0;
    for (const auto& node : ppl.nativeContext.layoutGraphResources) {
        for (const auto& [nameID, buffer] : node.uniformBuffers) {
            stats.numUploadBuffers += static_cast<uint32_t>(buffer.bufferPool.currentBuffers.size());
            stats.numUploadBufferViews += static_cast<uint32_t>(buffer.bufferPool.currentBufferViews.size());
            stats.numFreeUploadBuffers += static_cast<uint32_t>(buffer.bufferPool.freeBuffers.size());
            stats.numFreeUploadBufferViews += static_cast<uint32_t>(buffer.bufferPool.freeBufferViews.size());
        }
        stats.numDescriptorSets += static_cast<uint32_t>(node.descriptorSetPool.currentDescriptorSets.size());
        stats.numFreeDescriptorSets += static_cast<uint32_t>(node.descriptorSetPool.freeDescriptorSets.size());
    }
    // scene
    stats.numInstancingBuffers = 0;
    stats.numInstancingUniformBlocks = 0;
    for (const auto& [key, group] : ppl.nativeContext.resourceGroups) {
        stats.numInstancingBuffers += group.instancingBuffers.size();
        for (const auto& buffer : group.instancingBuffers) {
            stats.numInstancingUniformBlocks += static_cast<uint32_t>(buffer->getInstances().size());
        }
    }
}

#if CC_USE_RENDER_INSTANCE_TABLE && defined(CC_SERVER_MODE)
// Only a closed native builder in this translation unit can supply a
// source. The public JS-built graph has no such issuer. A matching shape,
// bootstrap flag or callback name alone never proves exclusive ownership.
struct FixedCameraSource final {
    const NativePipeline &pipeline;
    const scene::RenderScene &scene;
    const scene::Camera &camera;
    uint32_t passes;
    CameraDispatch *dispatch{};
    const NativeCameraPass::View *views{};
    const scene::Model *skybox{};
    const gfx::Texture *outputs[3]{};

    bool resourcesReady() const noexcept;

    static thread_local const FixedCameraSource *pending;

    bool accepts(const NativePipeline &ppl, const RenderGraph &rg) const noexcept {
        if (!scene::instanceTableStartup::status().active() ||
            !ppl.device || ppl.device != gfx::EmptyDevice::getInstance() ||
            &pipeline != &ppl || &rg != &ppl.renderGraph ||
            (dispatch ? (!views || !passes || passes > 3) : (passes != 2 && passes != 3)) ||
            rg.num_vertices() != passes * 3 || ppl.profiler) return false;
        if (!closed(ppl)) return false;
        if (dispatch) {
            const auto *root = Root::getInstance();
            if (!root || root->getPipeline() != &ppl ||
                std::find(root->getScenes().begin(), root->getScenes().end(), &scene) == root->getScenes().end() ||
                !scene::SceneInstances::readyForCamera(scene)) return false;
        } else if (scene::instanceTableStartup::status().state == scene::instanceTableStartup::State::Candidate) {
            return false; // the fixture issuer cannot select a production route
        }

        return matches(rg);
    }

    static bool closed(const NativePipeline &ppl) noexcept {
        const auto &hooks = ppl.custom;
        if (hooks.currentContext || !hooks.contexts.empty() || !hooks.renderPasses.empty() ||
            !hooks.renderSubpasses.empty() || !hooks.computePasses.empty() || !hooks.computeSubpasses.empty() ||
            !hooks.renderQueues.empty() || !hooks.renderCommands.empty()) return false;

        return true;
    }

    bool matches(const RenderGraph &rg) const noexcept {
        // Collection includes vertices later pruned by the dispatcher.
        for (uint32_t i = 0; i != passes * 3; i += 3) {
            if (!rg.holds<RasterPass_>(i) || !rg.holds<Queue_>(i + 1) || !rg.holds<Scene_>(i + 2) ||
                rg.get_parent(i) != RenderGraph::null_vertex() || rg.get_parent(i + 1) != i ||
                rg.get_parent(i + 2) != i + 1 ||
                !rg.getData(i).custom.empty() || !rg.getData(i + 1).custom.empty() ||
                !rg.getData(i + 2).custom.empty()) return false;
            const auto &pass = rg.value(RasterPass_{}, i);
            const auto &queue = rg.value(Queue_{}, i + 1);
            if (pass.showStatistics || pass.rasterViews.size() != 1 || !pass.computeViews.empty() ||
                !pass.textures.empty() || pass.subpassGraph.num_vertices() ||
                queue.hint != QueueHint::RENDER_TRANSPARENT ||
                queue.phaseID != rg.value(Queue_{}, 1).phaseID ||
                queue.passLayoutID != rg.value(Queue_{}, 1).passLayoutID) return false;
            const auto &data = rg.value(Scene_{}, i + 2);
            const auto *expected = views ? views[i / 3].camera : &camera;
            if (dispatch) {
                const auto &cameras = scene.getCameras();
                if (std::find(cameras.begin(), cameras.end(), expected) == cameras.end() ||
                    !expected || !expected->getNode()) return false;
            }
            if (data.scene != &scene || data.camera != expected || !expected || expected->getScene() != &scene ||
                data.light.light || data.light.probe ||
                data.light.level || data.light.culledByLight || data.shadingLight || data.flags != SceneFlags::BLEND ||
                data.cullingFlags != CullingFlags::CAMERA_FRUSTUM) return false;
        }
        const auto *octree = scene.getOctree();
        return (!octree || !octree->isEnabled()) && camera.getScene() == &scene;
    }
};
thread_local const FixedCameraSource *FixedCameraSource::pending{};

// A synchronous EmptyDevice draw has no outstanding device work on return.
// Reject arbitrary implementations, instancing and deferred transform updates.
// The closed root -> scene -> model -> submodel ownership chain, the owning
// pass/shader arrays and the registered target textures span the whole call.
// This relies on exclusive execution, never on an extra ref defeating destroy().
bool drawable(const scene::Model &model) noexcept {
    if (typeid(model) != typeid(scene::Model) || !model.isInited()) return false;
    if (model.getNode() && !model.getWorldBounds()) {
        // computeSortingDepth reads the transform, which can be rebound
        // independently of the visibility node after registration.
        const auto *transform = model.getTransform();
        if (model.getNode()->isTransformDirty() ||
            (!model.getSubModels().empty() && (!transform || transform->isTransformDirty()))) return false;
    }
    for (const auto &owned : model.getSubModels()) {
        const auto *sub = owned.get();
        if (!sub || typeid(*sub) != typeid(scene::SubModel) || sub->getOwner() != &model ||
            !dynamic_cast<gfx::EmptyInputAssembler *>(sub->getInputAssembler()) ||
            sub->getInputAssembler()->getVertexBuffers().empty() ||
            !dynamic_cast<gfx::EmptyDescriptorSet *>(sub->getDescriptorSet()) ||
            !sub->getDescriptorSet()->getLayout()) return false;
        const auto &passes = sub->getPasses();
        if (!passes || passes->size() != sub->getShaders().size()) return false;
        for (uint32_t i = 0; i < passes->size(); ++i) {
            const auto *pass = (*passes)[i].get();
            if (!pass || typeid(*pass) != typeid(scene::Pass) ||
                pass->getBatchingScheme() != scene::BatchingSchemes::NONE ||
                !dynamic_cast<gfx::EmptyDescriptorSet *>(pass->getDescriptorSet()) ||
                !pass->getDescriptorSet()->getLayout() ||
                !dynamic_cast<gfx::EmptyShader *>(sub->getShader(i)) ||
                sub->getShader(i)->getStages().empty()) return false;
        }
    }
    return true;
}

bool readyDevice(const NativePipeline &ppl) noexcept {
    const auto &commands = ppl.getCommandBuffers();
    if (!ppl.device || ppl.device != gfx::EmptyDevice::getInstance() ||
        !dynamic_cast<gfx::EmptyQueue *>(ppl.device->getQueue()) || commands.size() != 1 ||
        commands.front() != ppl.device->getCommandBuffer() ||
        !dynamic_cast<gfx::EmptyCommandBuffer *>(commands.front())) return false;
    return true;
}

const gfx::Texture *colorTexture(const ResourceGraph &resources, ResourceGraph::vertex_descriptor id) noexcept {
    const auto *texture = resources.value(PersistentTexture_{}, id).texture.get();
    const auto &desc = resources.getDesc(id);
    if (!dynamic_cast<const gfx::EmptyTexture *>(texture) || texture->isTextureView() ||
        !desc.width || !desc.height || !texture->getSize() ||
        desc.flags != ResourceFlags::COLOR_ATTACHMENT || desc.viewType != gfx::TextureType::TEX2D ||
        desc.width != texture->getWidth() || desc.height != texture->getHeight() ||
        desc.format != texture->getFormat() || texture->getInfo().samples != gfx::SampleCount::X1 ||
        (texture->getInfo().usage & gfx::TextureUsageBit::COLOR_ATTACHMENT) == gfx::TextureUsageBit::NONE) return nullptr;
    return texture;
}

// Recheck the original owning list and draw inputs independently of any
// candidate verdict. Called only within the closed synchronous invocation.
bool FixedCameraSource::resourcesReady() const noexcept {
    if (!readyDevice(pipeline) || !pipeline.pipelineSceneData || !pipeline.programLibrary) return false;
    const auto *sky = pipeline.pipelineSceneData->getSkybox();
    if ((sky && sky->isEnabled() ? sky->getModel() : nullptr) != skybox ||
        (skybox && !drawable(*skybox))) return false;
    for (const auto &model : scene.getModels()) {
        if (!model || model->getScene() != &scene || !drawable(*model)) return false;
    }
    const auto &resources = pipeline.resourceGraph;
    for (uint32_t i = 0; i < passes; ++i) {
        const auto &pass = pipeline.renderGraph.value(RasterPass_{}, i * 3);
        const auto id = resources.find(pass.rasterViews.begin()->first);
        if (id == ResourceGraph::null_vertex() || !resources.holds<PersistentTexture_>(id) ||
            colorTexture(resources, id) != outputs[i]) return false;
    }
    return true;
}
#endif

} // namespace

#if CC_USE_RENDER_INSTANCE_TABLE
CameraDispatch NativeCameraPass::execute(NativePipeline &ppl, const scene::RenderScene &scene,
                                         const View *views, uint32_t count) {
    CameraDispatch result;
#if CC_S3_DIRECT_CLIENT
    if (auto *outer = CameraAdmission::current; outer && outer->dispatch) {
        outer->interrupt();
        result.reason = CameraDispatch::Reason::Nested;
        return result;
    }
#endif
#if defined(CC_SERVER_MODE)
    using Reason = CameraDispatch::Reason;
    using State = scene::instanceTableStartup::State;
    result.reason = Reason::Inactive;
    if (!scene::instanceTableStartup::onBootstrapThread() || !scene::SceneInstances::active()) return result;
    result.reason = Reason::Nested;
    if (CameraAdmission::current || FixedCameraSource::pending) {
        if (CameraAdmission::current) CameraAdmission::current->interrupt();
        return result;
    }
    result.reason = Reason::UnsupportedDevice;
    if (!readyDevice(ppl)) return result;

    result.reason = Reason::CustomWork;
    if (ppl.profiler || !FixedCameraSource::closed(ppl) || !ppl.programLibrary || !ppl.pipelineSceneData ||
        ppl.renderGraph.num_vertices() || !ppl.builtinCSMs.empty() ||
        ppl.nativeContext.sceneCulling.numRenderQueues) return result;
    auto &layout = ppl.programLibrary->layoutGraph;
    const auto pass = layout.locate("default");
    if (pass == LayoutGraphData::null_vertex() ||
        layout.locate_child(pass, "default") == LayoutGraphData::null_vertex()) return result;

    result.reason = Reason::InvalidScene;
    const auto *root = Root::getInstance();
    if (!root || root->getPipeline() != &ppl || typeid(scene) != typeid(scene::RenderScene) ||
        std::find(root->getScenes().begin(), root->getScenes().end(), &scene) == root->getScenes().end() ||
        !scene::SceneInstances::readyForCamera(scene) || (scene.getOctree() && scene.getOctree()->isEnabled()) ||
        !views || !count || count > 3) return result;
    for (const auto &model : scene.getModels()) {
        if (!model || model->getScene() != &scene || !drawable(*model)) return result;
    }
    const auto *sky = ppl.pipelineSceneData->getSkybox();
    if (sky && sky->isEnabled() && sky->getModel() && !drawable(*sky->getModel())) return result;

    const auto &resources = ppl.resourceGraph;
    ResourceGraph::vertex_descriptor targets[3]{};
    for (uint32_t i = 0; i < count; ++i) {
        result.reason = Reason::InvalidScene;
        const auto *camera = views[i].camera;
        const auto &cameras = scene.getCameras();
        if (!camera || std::find(cameras.begin(), cameras.end(), camera) == cameras.end() ||
            typeid(*camera) != typeid(scene::Camera) || camera->getScene() != &scene || !camera->getNode()) return result;
        result.reason = Reason::InvalidTarget;
        if (!views[i].colorTarget || !*views[i].colorTarget) return result;
        const auto id = resources.find(views[i].colorTarget);
        if (id == ResourceGraph::null_vertex() || !resources.holds<PersistentTexture_>(id)) return result;
        const auto *texture = colorTexture(resources, id);
        if (!texture) return result;
        for (uint32_t j = 0; j < i; ++j) {
            if (resources.value(PersistentTexture_{}, targets[j]).texture.get() == texture) return result;
        }
        targets[i] = id;
    }

    // Build the only accepted graph here. It is never exposed to a caller
    // between creation and submission. Restore even on early rejection.
    struct Restore {
        NativePipeline &pipeline;
        RenderGraph saved;
        ~Restore() {
            FixedCameraSource::pending = nullptr;
            pipeline.nativeContext.sceneCulling.clear();
            pipeline.renderGraph = std::move(saved);
        }
    } restore{ppl, std::move(ppl.renderGraph)};
    auto &graph = ppl.renderGraph;
    graph = RenderGraph(ppl.get_allocator());
    for (uint32_t i = 0; i < count; ++i) {
        const auto &desc = resources.getDesc(targets[i]);
        auto [pid, lid] = addRenderPassVertex(graph, layout, desc.width, desc.height, 1, 0, "default");
        NativeRenderPassBuilder builder(&ppl, &graph, pid, &layout, lid);
        builder.addRenderTarget(views[i].colorTarget, gfx::LoadOp::CLEAR, gfx::StoreOp::STORE, gfx::Color{});
        std::unique_ptr<RenderQueueBuilder> queue(builder.addQueue(QueueHint::RENDER_TRANSPARENT, "default", ""));
        const auto parent = graph.num_vertices() - 1;
        graph.add_vertex(Scene_{}, std::piecewise_construct,
                         std::make_tuple(&scene, views[i].camera, SceneFlags::BLEND),
                         std::forward_as_tuple("scene"), std::tuple<>(), std::tuple<>(), std::tuple<>(), parent);
    }
    FixedCameraSource source{ppl, scene, *views[0].camera, count, &result, views};
    source.skybox = sky && sky->isEnabled() ? sky->getModel() : nullptr;
    for (uint32_t i = 0; i < count; ++i) {
        source.outputs[i] = resources.value(PersistentTexture_{}, targets[i]).texture.get();
    }
    result.reason = Reason::NoAdmission;
    if (!source.accepts(ppl, graph)) return result;
    const auto state = scene::instanceTableStartup::status().state;
    result.reason = state == State::Candidate ? Reason::Candidate :
                    state == State::Verify ? Reason::Verify : Reason::Maintain;
    FixedCameraSource::pending = &source;
    ppl.executeRenderGraph(graph);
    result.executed = true;
#endif
    return result;
}
#endif

void NativePipeline::executeRenderGraph(const RenderGraph& rg) {
#if CC_USE_RENDER_INSTANCE_TABLE && (defined(CC_SERVER_MODE) || CC_S3_DIRECT_CLIENT)
    if (auto *outer = CameraAdmission::current; outer && outer->dispatch) {
        outer->interrupt();
        return; // never clear or replace a live native queue
    }
    CameraAdmission admission(*this, rg, nativeContext.sceneCulling);
#if CC_S3_DIRECT_CLIENT
    clientCamera::Source client;
    const auto plan = client.prepare(*this, rg);
    const bool eligible = plan == clientCamera::Decision::Ready;
#if CC_USE_RENDER_BASELINE
    struct Trace {
        const clientCamera::Source &source;
        clientCamera::Decision plan;
        ~Trace() {
            if (!source.frame || !baseline::isCorrectnessEnabled()) return;
            const auto &r = source.result;
            std::fprintf(stderr, "S3 client generation=%llu plan=%u reason=%u selected=%u old=%u compared=%u "
                                 "rejected=%u aborted=%u queues=%u recorded=%u completed=%u\n",
                         static_cast<unsigned long long>(source.frame->generation), static_cast<unsigned>(plan),
                         static_cast<unsigned>(r.reason), r.selected, r.oldScans, r.compared, r.rejected,
                         static_cast<unsigned>(r.aborted), r.queues, r.recordings, source.flight.completed);
        }
    } trace{client, plan};
#endif
    if (plan == clientCamera::Decision::Invalid) return;
    if (eligible) {
        using State = scene::instanceTableStartup::State;
        client.result.reason = scene::instanceTableStartup::status().state == State::Candidate
            ? CameraDispatch::Reason::Candidate : CameraDispatch::Reason::Verify;
        client.result.executed = true;
        admission.dispatch = &client.result;
        admission.source = &client;
        admission.validate = [](const void *token, const NativePipeline &p, const RenderGraph &g, bool resources) noexcept {
            const auto &owner = *static_cast<const clientCamera::Source *>(token);
            return owner.accepts(p, g) && (!resources || owner.resources(true) == clientCamera::Decision::Ready);
        };
    }
#else
    const auto *source = FixedCameraSource::pending;
    FixedCameraSource::pending = nullptr;
    const bool eligible = source && !admission.interrupted && source->accepts(*this, rg);
    if (source && source->dispatch) {
        admission.dispatch = source->dispatch;
        if (!eligible) {
            admission.abortDispatch();
            return;
        }
        admission.source = source;
        admission.validate = [](const void *token, const NativePipeline &p, const RenderGraph &g, bool resources) noexcept {
            const auto &owner = *static_cast<const FixedCameraSource *>(token);
            return owner.accepts(p, g) && (!resources || owner.resourcesReady());
        };
    }
#endif
#endif
    auto& ppl = *this;
    auto* scratch = &ppl.unsyncPool;

    ppl.resourceGraph.validateSwapchains();

    RenderGraphContextCleaner contextCleaner(ppl.nativeContext);
    ResourceCleaner cleaner(ppl.resourceGraph);

    auto& lg = ppl.programLibrary->layoutGraph;
    FrameGraphDispatcher fgd(
        ppl.resourceGraph, rg,
        lg, &ppl.unsyncPool, scratch);
    fgd.enableMemoryAliasing(false);
    fgd.enablePassReorder(false);
    fgd.setParalellWeight(0);
    fgd.run();

    graph::ReferenceGraphView graphView{rg};
    const auto numVertices = rg.num_vertices();
    ccstd::pmr::vector<bool> validPasses(numVertices, true, scratch);
    ccstd::pmr::vector<graph::GraphColor> colors(numVertices, graph::GraphColor::WHITE, scratch);
    { // Mark all culled vertices
        RenderGraphCullVisitor visitor{{}, validPasses};
        for (const auto accessID : fgd.resourceAccessGraph.culledPasses) {
            const auto passID = fgd.resourceAccessGraph.getPassID(accessID);
            // The dispatcher's synthetic start and end have no render graph vertex.
            if (passID >= numVertices) {
                continue;
            }
            graph::depthFirstVisit(graphView, passID, visitor, colors, {}, scratch);
        }
    }

#if CC_S3_DIRECT_CLIENT
    if (eligible && (client.postProcess || client.builtinPass) &&
        std::find(validPasses.begin(), validPasses.end(), false) != validPasses.end()) return;
#endif
    // scene culling
    {
        auto& context = ppl.nativeContext;
        auto& sceneCulling = context.sceneCulling;
#if CC_USE_RENDER_INSTANCE_TABLE && (defined(CC_SERVER_MODE) || CC_S3_DIRECT_CLIENT)
        if (!CameraAdmission::intact(sceneCulling)) return;
#if CC_S3_DIRECT_CLIENT
        admission.offered = eligible && !admission.interrupted;
#else
        admission.offered = eligible && !admission.interrupted && source->accepts(ppl, rg);
#endif
#endif
        sceneCulling.buildRenderQueues(rg, lg, ppl);
#if CC_USE_RENDER_INSTANCE_TABLE && (defined(CC_SERVER_MODE) || CC_S3_DIRECT_CLIENT)
        if (!CameraAdmission::intact(sceneCulling)) return;
#endif
        auto& group = ppl.nativeContext.resourceGroups[context.nextFenceValue];
        // notice: we cannot use ranged-for of sceneCulling.renderQueues
        CC_EXPECTS(sceneCulling.numRenderQueues <= sceneCulling.renderQueues.size());
        for (uint32_t queueID = 0; queueID != sceneCulling.numRenderQueues; ++queueID) {
            const auto& queue = sceneCulling.renderQueues[queueID];
            extendResourceLifetime(queue, group);
        }
    }

    // light manangement
    {
        auto& ctx = ppl.nativeContext;
        ctx.lightResources.clear();
        ctx.lightResources.buildLights(
            ctx.sceneCulling,
            ppl.pipelineSceneData->isHDR(),
            ppl.pipelineSceneData->getShadows());
    }

    // Execute all valid passes
    {
        graph::FilteredGraphView visible{graphView, RenderGraphFilter{&validPasses}};

#if CC_USE_RENDER_INSTANCE_TABLE && (defined(CC_SERVER_MODE) || CC_S3_DIRECT_CLIENT)
        if (!CameraAdmission::intact(ppl.nativeContext.sceneCulling)) return;
#endif
        // Once entered, the guard submits recorded commands even on early exit.
#if CC_S3_DIRECT_CLIENT
        if (client.frame) ClientFlight::outcome = ClientFlight::Outcome::Cleanup;
        if (eligible) client.flight.recording = true;
#endif
        CommandSubmitter submit(ppl.device, ppl.getCommandBuffers());
#if CC_USE_RENDER_INSTANCE_TABLE && (defined(CC_SERVER_MODE) || CC_S3_DIRECT_CLIENT)
        // Command buffer begin may revoke the dispatch. Keep the submitter alive for cleanup.
        if (!CameraAdmission::intact(ppl.nativeContext.sceneCulling)) return;
#endif

        // upload buffers
        {
            auto& ctx = ppl.nativeContext;
#if CC_DEBUG
            submit.primaryCommandBuffer->beginMarker(makeMarkerInfo("Internal Upload", RASTER_UPLOAD_COLOR));
#endif
            // scene
            const auto& sceneCulling = ppl.nativeContext.sceneCulling;
            for (uint32_t queueID = 0; queueID != sceneCulling.numRenderQueues; ++queueID) {
                // notice: we cannot use ranged-for of sceneCulling.renderQueues
                CC_EXPECTS(sceneCulling.numRenderQueues <= sceneCulling.renderQueues.size());
                const auto& queue = sceneCulling.renderQueues[queueID];
                queue.opaqueInstancingQueue.uploadBuffers(submit.primaryCommandBuffer);
                queue.transparentInstancingQueue.uploadBuffers(submit.primaryCommandBuffer);
            }

            // lights
            ctx.lightResources.buildLightBuffer(submit.primaryCommandBuffer);
            ctx.lightResources.tryUpdateRenderSceneLocalDescriptorSet(sceneCulling);
#if CC_DEBUG
            submit.primaryCommandBuffer->endMarker();
#endif
        }

        ccstd::pmr::vector<ccstd::optional<gfx::Viewport>> viewportStack(scratch);
        viewportStack.reserve(4);

        // submit commands
        RenderGraphVisitorContext ctx{
            ppl.nativeContext,
            lg, rg, ppl.resourceGraph,
            fgd,
            validPasses,
            ppl.device, submit.primaryCommandBuffer,
            &ppl,
            programLibrary,
            viewportStack,
            CustomRenderGraphContext{
                custom.currentContext,
                &rg,
                &ppl.resourceGraph,
                submit.primaryCommandBuffer,
            },
            scratch};

        RenderGraphVisitor visitor{{}, ctx};
        std::fill(colors.begin(), colors.end(), graph::GraphColor::WHITE);
        for (const auto vertID : rg.sortedVertices) {
            if (rg.holds<RasterPass_>(vertID) ||
                rg.holds<Compute_>(vertID) ||
                rg.holds<Copy_>(vertID)) {
#if CC_USE_RENDER_INSTANCE_TABLE && (defined(CC_SERVER_MODE) || CC_S3_DIRECT_CLIENT)
                // No callback can run inside a closed pass. Recheck before
                // each valid traversal, including nodes sharing a queue.
                if (!CameraAdmission::intact(ppl.nativeContext.sceneCulling)) return;
#endif
#if CC_S3_DIRECT_CLIENT
                if (eligible && client.builtinPass) {
                    const auto& pass = rg.value(RasterPass_{}, vertID);
                    visitor.mountResources(pass);
                    if (!CameraAdmission::intact(ppl.nativeContext.sceneCulling) ||
                        !client.windowAttachments(true)) {
                        client.result.aborted = true;
                        return;
                    }
                    visitor.mountedWindow = &pass;
                    // FrameGraphDispatcher resolves attachments by the current pass ID.
                    ctx.currentInFlightPassID = vertID;
                    auto& target = fetchOrCreateFramebuffer(ctx, pass, scratch);
                    if (!target.framebuffer || !target.renderPass ||
                        !CameraAdmission::intact(ppl.nativeContext.sceneCulling) ||
                        !client.windowAttachments(true, target.framebuffer.get())) {
                        client.result.aborted = true;
                        return;
                    }
                }
#endif
                graph::depthFirstVisit(visible, vertID, visitor, colors, {}, scratch);
#if CC_USE_RENDER_INSTANCE_TABLE && (defined(CC_SERVER_MODE) || CC_S3_DIRECT_CLIENT)
                if (!CameraAdmission::intact(ppl.nativeContext.sceneCulling)) return;
#endif
            }
        }
    }

#if CC_S3_DIRECT_CLIENT
    if (client.frame && client.frame->executing() && ClientFlight::outcome != ClientFlight::Outcome::Failed &&
        (!eligible || !client.result.aborted)) {
        if (client.frame->windowStored && (!client.frame->needsQuad || client.frame->drewQuad))
            ClientFlight::outcome = ClientFlight::Outcome::Complete;
    }
#endif
    // collect statistics
    collectStatistics(*this, statistics);
}

} // namespace render

} // namespace cc

/****************************************************************************
 Copyright (c) 2026 Xiamen Yaji Software Co., Ltd.

 http://www.cocos.com

 Permission is hereby granted, free of charge, to any person obtaining a copy
 of this software and associated engine source code (the "Software"), to deal
 in the Software without restriction, including without limitation the rights
 to use, copy, modify, merge, publish, distribute, sublicense, and/or sell copies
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

#pragma once

#include <cstdint>

#include "base/Config.h"

/**
 * S1 render baseline recorder (Native side), independent module, default OFF.
 *
 * - Compile-time: CC_USE_RENDER_BASELINE (base/Config.h, default 0). When 0 every hook below is an
 *   inline no-op and the implementation file compiles to an empty unit.
 * - Runtime: env S1_BASELINE_MODE = correctness | performance | both, S1_BASELINE_OUT = output file.
 *   Without both, the recorder stays off. S1_BASELINE_DETAIL=0 (performance mode only) skips
 *   per-model Transform/Ubo/Merge timers and counters and flushes NDJSON every 32 frames.
 * - Output: one JSON line per frame (same shape as the TS module):
 *   {"frame":N,"timers":[...],"counters":[...],"queries":[...],"merges":[...],
 *    "queues":[...],"drawCalls":[...]}; per-object arrays are empty unless correctness is on.
 * - Names: model id = node name (fallback "<unnamed>"); view = camera name (fallback node name).
 */

namespace cc {
namespace render {
namespace baseline {

enum class Timer : uint32_t {
    SceneUpdate = 0,
    Lights,
    Transform,
    Ubo,
    Lod,
    CullTotal,
    CullCollect,
    CullFrustum,
    CullLight,
    QueueFill,
    Merge,
    Upload,
    COUNT,
};

enum class Counter : uint32_t {
    Registrations = 0,
    Removals,
    Models,
    ModelsEnabled,
    TransformChecks,
    TransformHits,
    UboHits,
    FrustumQueriesRequested,
    FrustumQueriesExecuted,
    LightQueriesExecuted,
    QueueCount,
    VisibleTotal,
    DrawItems,
    BatchCount,
    InstancedValidBytes,
    InstancedUploadedBytes,
    COUNT,
};

#if CC_USE_RENDER_BASELINE
bool isEnabled();
bool isCorrectnessEnabled();
bool detailEnabled();
uint64_t timeStart();
uint64_t detailTimeStart();
void timeEnd(Timer slot, uint64_t start);
void count(Counter counter, double n = 1.0);
void modelDestroying(const void *model);
void modelInitializing(const void *model, const void *scene);
void recordMembership(const void *model, const void *scene, bool added, bool wasPresent);
void beginFrame(uint32_t frame);
void endFrame();
void requestQuery(uint32_t resultId);
void recordQuery(uint32_t resultId, const void *models, uint32_t modelCount, uint32_t candidates,
    const void *camera, const void *light, uint32_t lightLevel, bool castShadow, const void *probe);
void recordMerge(const void *subModel, uint32_t passIdx);
void recordInstanceSlot(const void *buffer, uint32_t itemIndex, uint32_t slot, const void *subModel, uint32_t passIdx);
void recordInstanceUpload(const void *buffer, uint32_t itemIndex, const uint8_t *data, uint32_t validBytes,
    uint32_t stride, uint32_t count);
void recordLocalUbo(const void *buffer, const float *worldMatrix);
void recordDraw(const void *queue, const void *subModel, uint32_t passIdx, uint32_t lightByteOffset, bool transparent);
void recordUpload(uint32_t bytes);
void afterCulling(const void *culling);
void afterCullingTrace(const void *culling, const void *rg, const void *lg);
#else
inline bool isEnabled() { return false; }
inline bool isCorrectnessEnabled() { return false; }
inline bool detailEnabled() { return false; }
inline uint64_t timeStart() { return 0; }
inline uint64_t detailTimeStart() { return 0; }
inline void timeEnd(Timer /*slot*/, uint64_t /*start*/) {}
inline void count(Counter /*counter*/, double /*n*/ = 1.0) {}
inline void modelDestroying(const void *) {}
inline void modelInitializing(const void *, const void *) {}
inline void recordMembership(const void *, const void *, bool, bool) {}
inline void beginFrame(uint32_t /*frame*/) {}
inline void endFrame() {}
inline void requestQuery(uint32_t /*resultId*/) {}
inline void recordQuery(uint32_t /*resultId*/, const void * /*models*/, uint32_t /*modelCount*/, uint32_t /*candidates*/,
    const void * /*camera*/, const void * /*light*/, uint32_t /*lightLevel*/, bool /*castShadow*/, const void * /*probe*/) {}
inline void recordMerge(const void * /*subModel*/, uint32_t /*passIdx*/) {}
inline void recordInstanceSlot(const void * /*buffer*/, uint32_t /*itemIndex*/, uint32_t /*slot*/,
    const void * /*subModel*/, uint32_t /*passIdx*/) {}
inline void recordInstanceUpload(const void * /*buffer*/, uint32_t /*itemIndex*/, const uint8_t * /*data*/,
    uint32_t /*validBytes*/, uint32_t /*stride*/, uint32_t /*count*/) {}
inline void recordLocalUbo(const void * /*buffer*/, const float * /*worldMatrix*/) {}
inline void recordDraw(const void * /*queue*/, const void * /*subModel*/, uint32_t /*passIdx*/,
    uint32_t /*lightByteOffset*/, bool /*transparent*/) {}
inline void recordUpload(uint32_t /*bytes*/) {}
inline void afterCulling(const void * /*culling*/) {}
inline void afterCullingTrace(const void * /*culling*/, const void * /*rg*/, const void * /*lg*/) {}
#endif

} // namespace baseline
} // namespace render
} // namespace cc

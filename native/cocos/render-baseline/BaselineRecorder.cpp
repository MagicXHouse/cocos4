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

#include "render-baseline/BaselineRecorder.h"

#if CC_USE_RENDER_BASELINE

#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/TypedArray.h"
#include "core/scene-graph/Node.h"
#include "renderer/pipeline/InstancedBuffer.h"
#include "renderer/pipeline/custom/NativePipelineTypes.h"
#include "scene/Camera.h"
#include "scene/Model.h"
#include "scene/SubModel.h"

namespace cc {
namespace render {
namespace baseline {

namespace {

constexpr uint32_t MODE_CORRECTNESS = 1;
constexpr uint32_t MODE_PERFORMANCE = 2;

uint32_t g_mode = 0;
bool g_inited = false;
std::ofstream g_out;
bool g_outOpen = false;
uint32_t g_frame = 0;
double g_timers[static_cast<size_t>(Timer::COUNT)] = {};
double g_counters[static_cast<size_t>(Counter::COUNT)] = {};
std::unordered_map<uint32_t, uint32_t> g_requestedBy;

struct QueryRecord {
    std::string view;
    std::string query;
    uint32_t requestedBy{0};
    uint32_t candidates{0};
    std::vector<std::string> visible;
};
std::vector<QueryRecord> g_queries;

struct MergeRecord {
    std::string id;
    uint32_t pass{0};
    double worldX{0.0};
};
std::vector<MergeRecord> g_merges;

std::string jsonEscape (const std::string &in) {
    std::string out;
    out.reserve(in.size() + 2);
    for (const char c : in) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default: out += c; break;
        }
    }
    return out;
}

std::string nodeName (const void *nodePtr) {
    if (!nodePtr) return {};
    const auto *node = static_cast<const Node *>(nodePtr);
    return node->getName();
}

void initOnce () {
    if (g_inited) return;
    g_inited = true;
    const char *mode = std::getenv("S1_BASELINE_MODE");
    if (mode) {
        const std::string m(mode);
        if (m == "correctness") g_mode = MODE_CORRECTNESS;
        else if (m == "performance") g_mode = MODE_PERFORMANCE;
        else if (m == "both" || m == "all") g_mode = MODE_CORRECTNESS | MODE_PERFORMANCE;
    }
    const char *out = std::getenv("S1_BASELINE_OUT");
    if (g_mode != 0 && out && out[0] != '\0') {
        g_out.open(out, std::ios::out | std::ios::trunc);
        g_outOpen = g_out.is_open();
    }
    if (g_mode != 0 && !g_outOpen) g_mode = 0;
}

uint64_t nowNs () {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

} // namespace

bool isEnabled () {
    initOnce();
    return g_mode != 0;
}

uint64_t timeStart () {
    initOnce();
    return (g_mode & MODE_PERFORMANCE) != 0 ? nowNs() : 0;
}

void timeEnd (Timer slot, uint64_t start) {
    if (start == 0) return;
    const uint64_t dt = nowNs() - start;
    g_timers[static_cast<size_t>(slot)] += static_cast<double>(dt) / 1e6;
}

void count (Counter counter, double n) {
    if ((g_mode & MODE_PERFORMANCE) == 0) return;
    g_counters[static_cast<size_t>(counter)] += n;
}

void beginFrame (uint32_t frame) {
    initOnce();
    if (g_mode == 0) return;
    g_frame = frame;
    for (auto &t : g_timers) t = 0.0;
    for (auto &c : g_counters) c = 0.0;
    g_queries.clear();
    g_merges.clear();
    g_requestedBy.clear();
}

void endFrame () {
    if (g_mode == 0 || !g_outOpen) return;

    std::ostringstream os;
    os << "{\"frame\":" << g_frame << ",\"timers\":[";
    for (size_t i = 0; i < static_cast<size_t>(Timer::COUNT); ++i) {
        if (i) os << ',';
        os << g_timers[i];
    }
    os << "],\"counters\":[";
    for (size_t i = 0; i < static_cast<size_t>(Counter::COUNT); ++i) {
        if (i) os << ',';
        os << g_counters[i];
    }
    os << "],\"queries\":[";
    if ((g_mode & MODE_CORRECTNESS) != 0) {
        for (size_t i = 0; i < g_queries.size(); ++i) {
            const auto &q = g_queries[i];
            if (i) os << ',';
            os << "{\"view\":\"" << jsonEscape(q.view) << "\",\"query\":\"" << jsonEscape(q.query)
               << "\",\"requestedBy\":" << q.requestedBy << ",\"candidates\":" << q.candidates << ",\"visible\":[";
            for (size_t j = 0; j < q.visible.size(); ++j) {
                if (j) os << ',';
                os << '"' << jsonEscape(q.visible[j]) << '"';
            }
            os << "]}";
        }
    }
    os << "],\"merges\":[";
    if ((g_mode & MODE_CORRECTNESS) != 0) {
        for (size_t i = 0; i < g_merges.size(); ++i) {
            const auto &m = g_merges[i];
            if (i) os << ',';
            os << "{\"id\":\"" << jsonEscape(m.id) << "\",\"pass\":" << m.pass << ",\"worldX\":" << m.worldX << '}';
        }
    }
    os << "]}";
    g_out << os.str() << '\n';
    g_out.flush();
    g_queries.clear();
    g_merges.clear();
    g_requestedBy.clear();
}

void requestQuery (uint32_t resultId) {
    if (g_mode == 0) return;
    if ((g_mode & MODE_PERFORMANCE) != 0) {
        g_counters[static_cast<size_t>(Counter::FrustumQueriesRequested)] += 1.0;
    }
    if ((g_mode & MODE_CORRECTNESS) != 0) {
        g_requestedBy[resultId] += 1;
    }
}

void recordQuery (uint32_t resultId, const void *models, uint32_t modelCount, uint32_t candidates,
    const void *camera, const void * /*light*/, uint32_t /*lightLevel*/, bool /*castShadow*/, const void * /*probe*/) {
    if ((g_mode & MODE_CORRECTNESS) == 0) return;
    QueryRecord rec;
    const auto *cam = static_cast<const scene::Camera *>(camera);
    if (cam) {
        rec.view = cam->getName();
        if (rec.view.empty()) rec.view = nodeName(cam->getNode());
    }
    if (rec.view.empty()) rec.view = "unknown";
    rec.query = "camera-frustum";
    auto it = g_requestedBy.find(resultId);
    rec.requestedBy = it == g_requestedBy.end() ? 0 : it->second;
    rec.candidates = candidates;
    const auto *const *list = static_cast<const scene::Model *const *>(models);
    rec.visible.reserve(modelCount);
    for (uint32_t i = 0; i < modelCount; ++i) {
        const auto *model = list ? list[i] : nullptr;
        const auto *node = model ? model->getNode() : nullptr;
        rec.visible.emplace_back(node ? node->getName() : "<unnamed>");
    }
    g_queries.emplace_back(std::move(rec));
}

void recordMerge (const void *subModel, uint32_t passIdx) {
    if ((g_mode & MODE_CORRECTNESS) == 0) return;
    const auto *sm = static_cast<const scene::SubModel *>(subModel);
    if (!sm) return;
    MergeRecord rec;
    rec.pass = passIdx;
    const auto *owner = sm->getOwner();
    const auto *node = owner ? owner->getNode() : nullptr;
    rec.id = node ? node->getName() : "<unnamed>";
    const int32_t idx = sm->getInstancedWorldMatrixIndex();
    const auto &views = const_cast<scene::SubModel *>(sm)->getInstancedAttributeBlock().views;
    if (idx >= 0 && static_cast<size_t>(idx) < views.size()) {
        const auto &view = views[static_cast<size_t>(idx)];
        if (ccstd::holds_alternative<Float32Array>(view)) {
            rec.worldX = static_cast<double>(ccstd::get<Float32Array>(view)[3]);
        }
    }
    g_merges.emplace_back(std::move(rec));
}

void recordUpload (uint32_t bytes) {
    if ((g_mode & MODE_PERFORMANCE) == 0) return;
    g_counters[static_cast<size_t>(Counter::InstancedValidBytes)] += static_cast<double>(bytes);
    g_counters[static_cast<size_t>(Counter::InstancedUploadedBytes)] += static_cast<double>(bytes);
}

void afterCulling (const void *cullingPtr) {
    if ((g_mode & MODE_PERFORMANCE) == 0) return;
    const auto *c = static_cast<const SceneCulling *>(cullingPtr);
    if (!c) return;
    uint32_t visibleTotal = 0;
    for (uint32_t i = 0; i < c->numFrustumCulling && i < c->frustumCullingResults.size(); ++i) {
        visibleTotal += static_cast<uint32_t>(c->frustumCullingResults[i].size());
    }
    uint32_t drawItems = 0;
    uint32_t batchCount = 0;
    for (uint32_t q = 0; q < c->numRenderQueues && q < c->renderQueues.size(); ++q) {
        const auto &rq = c->renderQueues[q];
        drawItems += static_cast<uint32_t>(rq.opaqueQueue.instances.size());
        drawItems += static_cast<uint32_t>(rq.transparentQueue.instances.size());
        const RenderInstancingQueue *iqs[2] = {&rq.opaqueInstancingQueue, &rq.transparentInstancingQueue};
        for (const auto *iq : iqs) {
            for (const auto &ib : iq->instanceBuffers) {
                if (!ib) continue;
                for (const auto &item : ib->getInstances()) {
                    if (item.drawInfo.instanceCount > 0) {
                        batchCount += 1;
                        drawItems += item.drawInfo.instanceCount;
                    }
                }
            }
        }
    }
    g_counters[static_cast<size_t>(Counter::FrustumQueriesExecuted)] += static_cast<double>(c->numFrustumCulling);
    g_counters[static_cast<size_t>(Counter::LightQueriesExecuted)] += static_cast<double>(c->numLightBoundsCulling);
    g_counters[static_cast<size_t>(Counter::QueueCount)] += static_cast<double>(c->numRenderQueues);
    g_counters[static_cast<size_t>(Counter::VisibleTotal)] += static_cast<double>(visibleTotal);
    g_counters[static_cast<size_t>(Counter::DrawItems)] += static_cast<double>(drawItems);
    g_counters[static_cast<size_t>(Counter::BatchCount)] += static_cast<double>(batchCount);
}

} // namespace baseline
} // namespace render
} // namespace cc

#endif // CC_USE_RENDER_BASELINE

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

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "core/TypedArray.h"
#include "core/scene-graph/Node.h"
#include "render-baseline/MembershipWindow.h"
#include "renderer/core/PassUtils.h"
#include "renderer/gfx-base/GFXBuffer.h"
#include "renderer/gfx-base/GFXDef-common.h"
#include "renderer/gfx-base/GFXDescriptorSet.h"
#include "renderer/pipeline/Define.h"
#include "renderer/pipeline/InstancedBuffer.h"
#include "renderer/pipeline/custom/LayoutGraphTypes.h"
#include "renderer/pipeline/custom/NativePipelineTypes.h"
#include "renderer/pipeline/custom/RenderGraphTypes.h"
#include "scene/Camera.h"
#include "scene/Light.h"
#include "scene/Model.h"
#include "scene/Pass.h"
#include "scene/ReflectionProbe.h"
#include "scene/RenderScene.h"
#include "scene/SubModel.h"

namespace cc {
namespace render {
namespace baseline {

namespace {

constexpr uint32_t MODE_CORRECTNESS = 1;
constexpr uint32_t MODE_PERFORMANCE = 2;

uint32_t g_mode = 0;
bool g_detail = true;
bool g_inited = false;
std::ofstream g_out;
bool g_outOpen = false;
uint32_t g_frame = 0;
double g_timers[static_cast<size_t>(Timer::COUNT)] = {};
double g_counters[static_cast<size_t>(Counter::COUNT)] = {};
MembershipWindow g_membership;
std::unordered_map<uint32_t, uint32_t> g_requestedBy;

struct RequestOut {
    std::string id;
    std::string phase;
    uint32_t sceneFlags{0};
    uint32_t cullingFlags{0};
    std::string queue;
};

struct QueryRecord {
    uint32_t resultId{0xFFFFFFFF};
    std::string scene;
    std::string view;
    std::string query;
    std::string light;
    std::string probe;
    uint32_t lightLevel{0};
    bool castShadow{false};
    bool probePass{false};
    uint32_t requestedBy{0};
    uint32_t candidates{0};
    std::vector<std::string> visible;
    std::string id;
    std::vector<RequestOut> requests;
    std::vector<std::string> consumers;
};
std::vector<QueryRecord> g_queries;

struct MergeRecord {
    std::string id;
    uint32_t pass{0};
    double worldX{0.0};
};
std::vector<MergeRecord> g_merges;

struct DefineOut {
    std::string key;
    std::string valueJson;
};

struct AttributeOut {
    std::string name;
    std::string formatName;
    std::string type;
    uint32_t format{0};
    uint32_t offset{0};
    uint32_t size{0};
    uint32_t count{0};
    bool isNormalized{false};
    int32_t location{0};
};

struct DrawOut {
    std::string id;
    std::string bucket;
    std::string phase;
    std::string program;
    uint32_t submesh{0xFFFFFFFF};
    uint32_t pass{0};
    uint32_t occurrence{0};
    uint32_t order{0};
    int32_t passID{-1};
    int32_t phaseID{-1};
    uint32_t batchingScheme{0};
};

struct BatchMeta {
    bool initialized{false};
    uint32_t passIdx{0};
    uint32_t subMeshIdx{0xFFFFFFFF};
    uint32_t stride{0};
    std::string program;
    std::string shader;
    std::vector<DefineOut> defines;
    int32_t passID{-1};
    int32_t phaseID{-1};
    uint32_t batchingScheme{0};
    std::vector<AttributeOut> layout;
    std::vector<std::string> ids;
    bool hasUpload{false};
    uint32_t uploadValidBytes{0};
    uint32_t uploadCount{0};
    uint32_t uploadStride{0};
    std::vector<uint8_t> uploadData;
};

struct BatchRef {
    const void *buffer{nullptr};
    uint32_t itemIndex{0};
    std::string id;
    std::string bucket;
    std::string phase;
    uint32_t pass{0};
    uint32_t order{0};
    uint32_t instanceCount{0};
};

struct QueueRecord {
    std::string id;
    std::string query;
    std::string view;
    std::string phase;
    uint32_t sceneFlags{0};
    std::string lightBounds;
    std::vector<std::string> requests;
    std::vector<DrawOut> draws;
    std::vector<BatchRef> batches;
};
std::vector<QueueRecord> g_queues;

struct DrawCallRecord {
    std::string queue;
    std::string queryId;
    std::string view;
    std::string phase;
    std::string id;
    std::string bucket;
    std::string program;
    uint32_t order{0};
    uint32_t occurrence{0};
    uint32_t submesh{0xFFFFFFFF};
    uint32_t pass{0};
    int32_t passID{-1};
    int32_t phaseID{-1};
    uint32_t batchingScheme{0};
    uint32_t lightByteOffset{0xFFFFFFFF};
    bool hasBuffer{false};
    bool dataAvailable{false};
    bool dataFromStaging{false};
    std::string descriptorSetKey;
    std::string bufferKey;
    uint32_t bufferSize{0};
    uint32_t bufferStride{0};
    uint32_t bufferUsage{0};
    uint32_t bufferMemUsage{0};
    std::vector<float> worldMatrix;
};
std::vector<DrawCallRecord> g_drawCalls;

struct DrawCounterState {
    uint32_t order{0};
    std::unordered_map<std::string, uint32_t> occurrence;
};

std::map<std::pair<const void *, uint32_t>, BatchMeta> g_batchMeta;
std::unordered_map<const void *, size_t> g_drawQueueByPtr;
std::unordered_map<const void *, DrawCounterState> g_drawCounters;
std::unordered_map<const void *, std::string> g_uboKeys;
std::unordered_map<const void *, std::vector<float>> g_localUboWrites;
std::unordered_map<std::string, uint32_t> g_signatureCount;
std::unordered_map<const void *, std::string> g_lightNames;
std::unordered_map<const void *, std::string> g_probeNames;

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

std::string modelName (const scene::Model *model) {
    if (!model) return "<unnamed>";
    const auto *node = model->getNode();
    return node ? node->getName() : "<unnamed>";
}

std::string cameraName (const scene::Camera *camera) {
    if (!camera) return "unknown";
    std::string view = camera->getName();
    if (view.empty()) view = nodeName(camera->getNode());
    return view.empty() ? "unknown" : view;
}

std::string lightName (const scene::Light *light) {
    if (!light) return {};
    auto it = g_lightNames.find(light);
    if (it != g_lightNames.end()) return it->second;
    std::string name = light->getName();
    if (name.empty()) name = nodeName(light->getNode());
    g_lightNames.emplace(light, name);
    return name;
}

std::string probeName (const scene::ReflectionProbe *probe) {
    if (!probe) return {};
    auto it = g_probeNames.find(probe);
    if (it != g_probeNames.end()) return it->second;
    auto *mutableProbe = const_cast<scene::ReflectionProbe *>(probe);
    std::string name = nodeName(mutableProbe->getNode());
    if (name.empty() && mutableProbe->getCameraNode()) name = nodeName(mutableProbe->getCameraNode());
    g_probeNames.emplace(probe, name);
    return name;
}

std::string phaseName (const LayoutGraphData &lg, uint32_t phaseID) {
    if (phaseID != 0xFFFFFFFF && phaseID < static_cast<uint32_t>(lg.num_vertices())) {
        const auto &name = lg.getName(static_cast<LayoutGraphData::vertex_descriptor>(phaseID));
        return std::string(name.c_str(), name.size());
    }
    return "#" + std::to_string(phaseID);
}

std::string makeUniqueId (const std::string &base) {
    const uint32_t occurrence = g_signatureCount[base]++;
    return base + "#" + std::to_string(occurrence);
}

std::string formatTypeName (gfx::FormatType type) {
    switch (type) {
        case gfx::FormatType::FLOAT:
        case gfx::FormatType::UFLOAT: return "float";
        case gfx::FormatType::UINT: return "uint";
        case gfx::FormatType::INT: return "int";
        default: return "other";
    }
}

std::string macroToJson (const MacroValue &value) {
    if (ccstd::holds_alternative<int32_t>(value)) {
        return std::to_string(ccstd::get<int32_t>(value));
    }
    if (ccstd::holds_alternative<bool>(value)) {
        return ccstd::get<bool>(value) ? "true" : "false";
    }
    if (ccstd::holds_alternative<ccstd::string>(value)) {
        return "\"" + jsonEscape(ccstd::get<ccstd::string>(value)) + "\"";
    }
    return "null";
}

std::string bytesToHex (const uint8_t *data, uint32_t size) {
    static const char HEX[] = "0123456789abcdef";
    std::string out;
    out.reserve(size * 2);
    for (uint32_t i = 0; i < size; ++i) {
        out += HEX[(data[i] >> 4) & 0xF];
        out += HEX[data[i] & 0xF];
    }
    return out;
}

void initBatchPassMeta (BatchMeta &meta, const scene::Pass *pass) {
    if (!pass) return;
    meta.program = pass->getProgram();
    meta.passID = static_cast<int32_t>(pass->getPassID());
    meta.phaseID = static_cast<int32_t>(pass->getPhaseID());
    meta.batchingScheme = static_cast<uint32_t>(pass->getBatchingScheme());
    meta.defines.clear();
    for (const auto &entry : pass->getDefines()) {
        DefineOut d;
        d.key = entry.first;
        d.valueJson = macroToJson(entry.second);
        meta.defines.emplace_back(std::move(d));
    }
}

void initBatchLayout (BatchMeta &meta, const scene::SubModel *subModel, uint32_t passIdx) {
    if (!subModel) return;
    auto *mutableSubModel = const_cast<scene::SubModel *>(subModel);
    const auto &attrs = mutableSubModel->getInstancedAttributeBlock();
    meta.stride = attrs.buffer.length();
    meta.layout.clear();
    uint32_t offset = 0;
    for (const auto &attribute : attrs.attributes) {
        const auto &info = gfx::GFX_FORMAT_INFOS[static_cast<uint32_t>(attribute.format)];
        AttributeOut a;
        a.name = attribute.name;
        a.format = static_cast<uint32_t>(attribute.format);
        a.formatName = info.name;
        a.offset = offset;
        a.size = info.size;
        a.count = info.count;
        a.type = formatTypeName(info.type);
        a.isNormalized = attribute.isNormalized;
        a.location = static_cast<int32_t>(attribute.location);
        meta.layout.emplace_back(std::move(a));
        offset += info.size;
    }
    const auto *shader = mutableSubModel->getShader(passIdx);
    if (shader) meta.shader = shader->getName();
    const auto *owner = mutableSubModel->getOwner();
    if (owner) {
        const auto &subModels = owner->getSubModels();
        for (uint32_t i = 0; i < static_cast<uint32_t>(subModels.size()); ++i) {
            if (subModels[i].get() == subModel) {
                meta.subMeshIdx = i;
                break;
            }
        }
    }
}

BatchMeta *findBatchMeta (const void *buffer, uint32_t itemIndex) {
    auto it = g_batchMeta.find({buffer, itemIndex});
    return it == g_batchMeta.end() ? nullptr : &it->second;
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
    const char *detail = std::getenv("S1_BASELINE_DETAIL");
    if (detail && std::string(detail) == "0") g_detail = false;
    const char *out = std::getenv("S1_BASELINE_OUT");
    if (g_mode != 0 && out && out[0] != '\0') {
        g_out.open(out, std::ios::out | std::ios::trunc);
        g_outOpen = g_out.is_open();
    }
    if (g_mode != 0 && !g_outOpen) g_mode = 0;
    g_membership.reset(g_mode != 0, (g_mode & MODE_CORRECTNESS) != 0);
}

MembershipWindow::Key membershipKey(const scene::Model *model, const void *owner) {
    const auto *node = model->getNode();
    // A single transient token for the rebind handshake. Never retain a node or model across frames.
    const auto token = node && !node->getUuid().empty() ? std::hash<std::string>{}(node->getUuid()) : 0;
    return {model, owner, token};
}

uint64_t nowNs () {
    return static_cast<uint64_t>(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}

uint32_t nearestQueryIndex (uint32_t resultId) {
    for (uint32_t i = 0; i < static_cast<uint32_t>(g_queries.size()); ++i) {
        if (g_queries[i].resultId == resultId) return i;
    }
    return 0xFFFFFFFF;
}

} // namespace

bool isEnabled () {
    initOnce();
    return g_mode != 0;
}

bool isCorrectnessEnabled () {
    initOnce();
    return (g_mode & MODE_CORRECTNESS) != 0;
}

bool detailEnabled () {
    initOnce();
    return g_detail;
}

uint64_t timeStart () {
    initOnce();
    return (g_mode & MODE_PERFORMANCE) != 0 ? nowNs() : 0;
}

uint64_t detailTimeStart () {
    initOnce();
    if (!g_detail) return 0;
    return (g_mode & MODE_PERFORMANCE) != 0 ? nowNs() : 0;
}

void timeEnd (Timer slot, uint64_t start) {
    if (start == 0) return;
    const uint64_t dt = nowNs() - start;
    g_timers[static_cast<size_t>(slot)] += static_cast<double>(dt) / 1e6;
}

void count (Counter counter, double n) {
    initOnce();
    if ((g_mode & MODE_PERFORMANCE) == 0) return;
    if (!g_detail
        && (counter == Counter::ModelsEnabled || counter == Counter::TransformChecks
            || counter == Counter::TransformHits || counter == Counter::UboHits)) {
        return;
    }
    g_counters[static_cast<size_t>(counter)] += n;
}

void modelDestroying(const void *ptr) {
    if (!isEnabled()) return;
    const auto *model = static_cast<const scene::Model *>(ptr);
    g_membership.destroying(membershipKey(model, model->getScene()));
}

void modelInitializing(const void *model, const void *owner) {
    if (isEnabled()) g_membership.initializing(model, owner);
}

void recordMembership(const void *ptr, const void *owner, bool added, bool wasPresent) {
    if (!isEnabled()) return;
    const auto *model = static_cast<const scene::Model *>(ptr);
    const bool present = model->getScene() == owner;
    const auto *node = model->getNode();
    g_membership.record(membershipKey(model, owner), added, wasPresent != present,
                        (g_mode & MODE_CORRECTNESS) && node ? node->getName().c_str() : "<unnamed>");
}

void beginFrame (uint32_t frame) {
    initOnce();
    if (g_mode == 0) return;
    g_frame = frame;
    g_membership.beginFrame(frame);
    for (auto &t : g_timers) t = 0.0;
    for (auto &c : g_counters) c = 0.0;
    g_queries.clear();
    g_merges.clear();
    g_queues.clear();
    g_drawCalls.clear();
    g_requestedBy.clear();
    g_batchMeta.clear();
    g_drawQueueByPtr.clear();
    g_drawCounters.clear();
    g_uboKeys.clear();
    g_signatureCount.clear();
    g_lightNames.clear();
    g_probeNames.clear();
}

void endFrame () {
    if (g_mode == 0 || !g_outOpen) return;

    const auto membership = g_membership.endFrame();
    count(Counter::Registrations, membership.registrations);
    count(Counter::Removals, membership.removalHooks);
    const bool correctness = (g_mode & MODE_CORRECTNESS) != 0;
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
    os << "],\"membership\":{\"additions\":" << membership.additions
       << ",\"removals\":" << membership.removals << ",\"valid\":" << (membership.valid ? "true" : "false");
    if (correctness) {
        os << ",\"events\":[";
        for (size_t i = 0; i < membership.events.size(); ++i) {
            const auto &event = membership.events[i];
            if (i) os << ',';
            os << "{\"id\":\"" << jsonEscape(event.id) << "\",\"added\":" << (event.added ? "true" : "false")
               << ",\"logical\":" << (event.logical ? "true" : "false")
               << ",\"beforeBegin\":" << (event.beforeBegin ? "true" : "false") << '}';
        }
        os << ']';
    }
    os << "},\"queries\":[";
    if (correctness) {
        for (size_t i = 0; i < g_queries.size(); ++i) {
            const auto &q = g_queries[i];
            if (i) os << ',';
            os << "{\"id\":\"" << jsonEscape(q.id) << "\",\"scene\":\"" << jsonEscape(q.scene)
               << "\",\"view\":\"" << jsonEscape(q.view) << "\",\"query\":\"" << jsonEscape(q.query)
               << "\",\"light\":" << (q.light.empty() ? "null" : "\"" + jsonEscape(q.light) + "\"")
               << ",\"lightLevel\":" << q.lightLevel
               << ",\"castShadow\":" << (q.castShadow ? "true" : "false")
               << ",\"probe\":" << (q.probe.empty() ? "null" : "\"" + jsonEscape(q.probe) + "\"")
               << ",\"probePass\":" << (q.probePass ? "true" : "false")
               << ",\"requestedBy\":" << q.requestedBy
               << ",\"candidates\":" << q.candidates << ",\"visible\":[";
            for (size_t j = 0; j < q.visible.size(); ++j) {
                if (j) os << ',';
                os << '"' << jsonEscape(q.visible[j]) << '"';
            }
            os << "],\"requests\":[";
            for (size_t j = 0; j < q.requests.size(); ++j) {
                const auto &r = q.requests[j];
                if (j) os << ',';
                os << "{\"id\":\"" << jsonEscape(r.id) << "\",\"phase\":\"" << jsonEscape(r.phase)
                   << "\",\"sceneFlags\":" << r.sceneFlags << ",\"cullingFlags\":" << r.cullingFlags
                   << ",\"queue\":\"" << jsonEscape(r.queue) << "\"}";
            }
            os << "],\"consumers\":[";
            for (size_t j = 0; j < q.consumers.size(); ++j) {
                if (j) os << ',';
                os << '"' << jsonEscape(q.consumers[j]) << '"';
            }
            os << "]}";
        }
    }
    os << "],\"merges\":[";
    if (correctness) {
        for (size_t i = 0; i < g_merges.size(); ++i) {
            const auto &m = g_merges[i];
            if (i) os << ',';
            os << "{\"id\":\"" << jsonEscape(m.id) << "\",\"pass\":" << m.pass << ",\"worldX\":" << m.worldX << '}';
        }
    }
    os << "],\"queues\":[";
    if (correctness) {
        for (size_t qi = 0; qi < g_queues.size(); ++qi) {
            const auto &q = g_queues[qi];
            if (qi) os << ',';
            os << "{\"id\":\"" << jsonEscape(q.id) << "\",\"query\":\"" << jsonEscape(q.query)
               << "\",\"view\":\"" << jsonEscape(q.view) << "\",\"phase\":\"" << jsonEscape(q.phase)
               << "\",\"sceneFlags\":" << q.sceneFlags
               << ",\"lightBounds\":" << (q.lightBounds.empty() ? "null" : "\"" + jsonEscape(q.lightBounds) + "\"")
               << ",\"requests\":[";
            for (size_t i = 0; i < q.requests.size(); ++i) {
                if (i) os << ',';
                os << '"' << jsonEscape(q.requests[i]) << '"';
            }
            os << "],\"draws\":[";
            for (size_t i = 0; i < q.draws.size(); ++i) {
                const auto &d = q.draws[i];
                if (i) os << ',';
                os << "{\"id\":\"" << jsonEscape(d.id) << "\",\"bucket\":\"" << jsonEscape(d.bucket)
                   << "\",\"phase\":\"" << jsonEscape(d.phase) << "\",\"submesh\":" << static_cast<int32_t>(d.submesh)
                   << ",\"pass\":" << d.pass << ",\"occurrence\":" << d.occurrence << ",\"order\":" << d.order
                   << ",\"program\":\"" << jsonEscape(d.program) << "\",\"passID\":" << d.passID
                   << ",\"phaseID\":" << d.phaseID << ",\"batchingScheme\":" << d.batchingScheme << '}';
            }
            os << "],\"batches\":[";
            for (size_t bi = 0; bi < q.batches.size(); ++bi) {
                const auto &b = q.batches[bi];
                const BatchMeta *meta = findBatchMeta(b.buffer, b.itemIndex);
                if (bi) os << ',';
                os << "{\"id\":\"" << jsonEscape(b.id) << "\",\"bucket\":\"" << jsonEscape(b.bucket)
                   << "\",\"phase\":\"" << jsonEscape(b.phase) << "\",\"pass\":" << b.pass
                   << ",\"submesh\":" << (meta ? static_cast<int32_t>(meta->subMeshIdx) : -1)
                   << ",\"order\":" << b.order
                   << ",\"program\":\"" << jsonEscape(meta ? meta->program : std::string()) << "\""
                   << ",\"shader\":\"" << jsonEscape(meta ? meta->shader : std::string()) << "\""
                   << ",\"defines\":{";
                if (meta) {
                    for (size_t di = 0; di < meta->defines.size(); ++di) {
                        if (di) os << ',';
                        os << '"' << jsonEscape(meta->defines[di].key) << "\":" << meta->defines[di].valueJson;
                    }
                }
                os << "},\"passID\":" << (meta ? meta->passID : -1)
                   << ",\"phaseID\":" << (meta ? meta->phaseID : -1)
                   << ",\"batchingScheme\":" << (meta ? meta->batchingScheme : 0)
                   << ",\"stride\":" << (meta ? meta->stride : 0)
                   << ",\"instanceCount\":" << b.instanceCount << ",\"layout\":[";
                if (meta) {
                    for (size_t ai = 0; ai < meta->layout.size(); ++ai) {
                        const auto &a = meta->layout[ai];
                        if (ai) os << ',';
                        os << "{\"name\":\"" << jsonEscape(a.name) << "\",\"format\":" << a.format
                           << ",\"formatName\":\"" << jsonEscape(a.formatName) << "\",\"offset\":" << a.offset
                           << ",\"size\":" << a.size << ",\"count\":" << a.count << ",\"type\":\""
                           << jsonEscape(a.type) << "\",\"isNormalized\":" << (a.isNormalized ? "true" : "false")
                           << ",\"location\":" << a.location << '}';
                    }
                }
                os << "],\"instances\":[";
                for (uint32_t slot = 0; slot < b.instanceCount; ++slot) {
                    if (slot) os << ',';
                    std::string id;
                    if (meta && slot < meta->ids.size()) id = meta->ids[slot];
                    os << "{\"slot\":" << slot << ",\"id\":\"" << jsonEscape(id) << "\",\"attributes\":{";
                    if (meta && meta->hasUpload && meta->uploadStride > 0) {
                        const uint32_t baseSlot = slot * meta->uploadStride;
                        bool firstAttr = true;
                        for (const auto &a : meta->layout) {
                            const uint32_t componentBytes = a.count > 0 ? a.size / a.count : 0;
                            if (componentBytes != 4 ||
                                (a.type != "float" && a.type != "uint" && a.type != "int")) {
                                continue;
                            }
                            const uint32_t base = baseSlot + a.offset;
                            if (base + a.size > meta->uploadData.size()) continue;
                            if (!firstAttr) os << ',';
                            firstAttr = false;
                            os << '"' << jsonEscape(a.name) << "\":[";
                            for (uint32_t c = 0; c < a.count; ++c) {
                                if (c) os << ',';
                                const uint8_t *p = meta->uploadData.data() + base + c * 4;
                                if (a.type == "float") {
                                    float v = 0.0F;
                                    std::memcpy(&v, p, sizeof(float));
                                    os << v;
                                } else if (a.type == "uint") {
                                    uint32_t v = 0;
                                    std::memcpy(&v, p, sizeof(uint32_t));
                                    os << v;
                                } else {
                                    int32_t v = 0;
                                    std::memcpy(&v, p, sizeof(int32_t));
                                    os << v;
                                }
                            }
                            os << ']';
                        }
                    }
                    os << "}}";
                }
                os << "],\"upload\":";
                if (meta && meta->hasUpload) {
                    os << "{\"validBytes\":" << meta->uploadValidBytes << ",\"count\":" << meta->uploadCount
                       << ",\"stride\":" << meta->uploadStride << ",\"dataHex\":\""
                       << bytesToHex(meta->uploadData.data(), static_cast<uint32_t>(meta->uploadData.size()))
                       << "\",\"captured\":true}";
                } else {
                    os << "null";
                }
                os << '}';
            }
            os << "]}";
        }
    }
    os << "],\"drawCalls\":[";
    if (correctness) {
        for (size_t i = 0; i < g_drawCalls.size(); ++i) {
            const auto &d = g_drawCalls[i];
            if (i) os << ',';
            os << "{\"queue\":\"" << jsonEscape(d.queue) << "\",\"query\":\"" << jsonEscape(d.queryId)
               << "\",\"view\":\"" << jsonEscape(d.view) << "\",\"phase\":\"" << jsonEscape(d.phase)
               << "\",\"id\":\"" << jsonEscape(d.id) << "\",\"bucket\":\"" << jsonEscape(d.bucket)
               << "\",\"rawOrder\":" << d.order << ",\"rawOccurrence\":" << d.occurrence
               << ",\"submesh\":" << static_cast<int32_t>(d.submesh) << ",\"pass\":" << d.pass
               << ",\"program\":\"" << jsonEscape(d.program) << "\",\"passID\":" << d.passID
               << ",\"phaseID\":" << d.phaseID << ",\"batchingScheme\":" << d.batchingScheme
               << ",\"binding\":{\"set\":\"local\",\"binding\":" << pipeline::UBOLocal::BINDING
               << ",\"descriptorSet\":\"" << jsonEscape(d.descriptorSetKey) << "\",\"buffer\":\""
               << jsonEscape(d.bufferKey) << "\",\"bufferSize\":" << d.bufferSize
               << ",\"bufferStride\":" << d.bufferStride << ",\"bufferUsage\":" << d.bufferUsage
               << ",\"bufferMemUsage\":" << d.bufferMemUsage
               << ",\"dynamicOffset\":";
            if (d.lightByteOffset == 0xFFFFFFFF) os << "null";
            else os << d.lightByteOffset;
            os << ",\"dataOffset\":0,\"dataAvailable\":" << (d.dataAvailable ? "true" : "false")
               << ",\"dataFromStaging\":" << (d.dataFromStaging ? "true" : "false")
               << ",\"worldMatrix\":[";
            for (size_t j = 0; j < d.worldMatrix.size(); ++j) {
                if (j) os << ',';
                os << d.worldMatrix[j];
            }
            os << "],\"worldX\":";
            if (d.worldMatrix.size() > 12) os << d.worldMatrix[12];
            else os << "null";
            os << "}}";
        }
    }
    os << "]}";
    g_out << os.str() << '\n';
    if (g_detail || (g_frame % 32) == 0) g_out.flush();
    g_queries.clear();
    g_merges.clear();
    g_queues.clear();
    g_drawCalls.clear();
    g_requestedBy.clear();
    g_batchMeta.clear();
    g_drawQueueByPtr.clear();
    g_drawCounters.clear();
    g_uboKeys.clear();
    g_signatureCount.clear();
    g_lightNames.clear();
    g_probeNames.clear();
}

void requestQuery (uint32_t resultId) {
    initOnce();
    if (g_mode == 0) return;
    if ((g_mode & MODE_PERFORMANCE) != 0) {
        g_counters[static_cast<size_t>(Counter::FrustumQueriesRequested)] += 1.0;
    }
    if ((g_mode & MODE_CORRECTNESS) != 0) {
        g_requestedBy[resultId] += 1;
    }
}

void recordQuery (uint32_t resultId, const void *models, uint32_t modelCount, uint32_t candidates,
    const void *camera, const void *light, uint32_t lightLevel, bool castShadow, const void *probe) {
    if ((g_mode & MODE_CORRECTNESS) == 0) return;
    QueryRecord rec;
    rec.resultId = resultId;
    const auto *cam = static_cast<const scene::Camera *>(camera);
    rec.view = cameraName(cam);
    if (cam && cam->getScene()) rec.scene = cam->getScene()->getName();
    if (rec.scene.empty()) rec.scene = "<unnamed-scene>";
    rec.query = "camera-frustum";
    rec.light = lightName(static_cast<const scene::Light *>(light));
    rec.lightLevel = lightLevel;
    rec.castShadow = castShadow;
    rec.probe = probeName(static_cast<const scene::ReflectionProbe *>(probe));
    auto it = g_requestedBy.find(resultId);
    rec.requestedBy = it == g_requestedBy.end() ? 0 : it->second;
    rec.candidates = candidates;
    const auto *const *list = static_cast<const scene::Model *const *>(models);
    rec.visible.reserve(modelCount);
    for (uint32_t i = 0; i < modelCount; ++i) {
        const auto *model = list ? list[i] : nullptr;
        rec.visible.emplace_back(modelName(model));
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
    rec.id = modelName(owner);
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

void recordInstanceSlot (const void *buffer, uint32_t itemIndex, uint32_t slot, const void *subModelPtr, uint32_t passIdx) {
    if ((g_mode & MODE_CORRECTNESS) == 0) return;
    const auto *subModel = static_cast<const scene::SubModel *>(subModelPtr);
    if (!subModel || !buffer) return;
    auto &meta = g_batchMeta[{buffer, itemIndex}];
    if (!meta.initialized) {
        meta.initialized = true;
        meta.passIdx = passIdx;
        const auto *pass = subModel->getPass(passIdx);
        initBatchPassMeta(meta, pass);
        initBatchLayout(meta, subModel, passIdx);
    }
    if (meta.ids.size() <= slot) meta.ids.resize(slot + 1);
    meta.ids[slot] = modelName(subModel->getOwner());
}

void recordInstanceUpload (const void *buffer, uint32_t itemIndex, const uint8_t *data, uint32_t validBytes,
    uint32_t stride, uint32_t count) {
    if ((g_mode & MODE_CORRECTNESS) == 0) return;
    if (!buffer) return;
    auto &meta = g_batchMeta[{buffer, itemIndex}];
    meta.hasUpload = true;
    meta.uploadValidBytes = validBytes;
    meta.uploadStride = stride;
    meta.uploadCount = count;
    meta.uploadData.clear();
    if (data && validBytes > 0) {
        meta.uploadData.assign(data, data + validBytes);
    }
}

void recordLocalUbo (const void *buffer, const float *worldMatrix) {
    if ((g_mode & MODE_CORRECTNESS) == 0 || !buffer || !worldMatrix) return;
    g_localUboWrites[buffer] = std::vector<float>(worldMatrix, worldMatrix + 16);
}

void recordDraw (const void *queue, const void *subModelPtr, uint32_t passIdx, uint32_t lightByteOffset, bool transparent) {
    if ((g_mode & MODE_CORRECTNESS) == 0) return;
    const auto *subModel = static_cast<const scene::SubModel *>(subModelPtr);
    if (!subModel) return;
    const auto *owner = subModel->getOwner();
    std::string id = modelName(owner);
    uint32_t submesh = 0xFFFFFFFF;
    if (owner) {
        const auto &subModels = owner->getSubModels();
        for (uint32_t i = 0; i < static_cast<uint32_t>(subModels.size()); ++i) {
            if (subModels[i].get() == subModel) {
                submesh = i;
                break;
            }
        }
    }
    DrawCallRecord rec;
    rec.id = id;
    rec.submesh = submesh;
    rec.pass = passIdx;
    rec.bucket = transparent ? "transparent" : "opaque";
    rec.lightByteOffset = lightByteOffset;
    const auto *pass = subModel->getPass(passIdx);
    if (pass) {
        rec.program = pass->getProgram();
        rec.passID = static_cast<int32_t>(pass->getPassID());
        rec.phaseID = static_cast<int32_t>(pass->getPhaseID());
        rec.batchingScheme = static_cast<uint32_t>(pass->getBatchingScheme());
    }
    const auto qit = g_drawQueueByPtr.find(queue);
    size_t queueIdx = static_cast<size_t>(-1);
    if (qit != g_drawQueueByPtr.end()) {
        queueIdx = qit->second;
        const auto &qr = g_queues[queueIdx];
        rec.queue = qr.id;
        rec.queryId = qr.query;
        rec.view = qr.view;
        rec.phase = qr.phase;
    }
    if (queueIdx != static_cast<size_t>(-1)) {
        auto &state = g_drawCounters[queue];
        rec.order = state.order++;
        const std::string key = rec.bucket + "|" + rec.id + "|" + std::to_string(submesh) + "|" + std::to_string(passIdx);
        rec.occurrence = state.occurrence[key]++;
    }

    const auto *descriptorSet = subModel->getDescriptorSet();
    if (descriptorSet) {
        rec.descriptorSetKey = "local:" + id + ":" + std::to_string(submesh);
        const gfx::Buffer *bound = descriptorSet->getBuffer(pipeline::UBOLocal::BINDING);
        if (bound) {
            rec.hasBuffer = true;
            auto keyIt = g_uboKeys.find(bound);
            if (keyIt == g_uboKeys.end()) {
                const std::string key = "localBuffer:" + id + ":" + std::to_string(submesh);
                keyIt = g_uboKeys.emplace(bound, key).first;
            }
            rec.bufferKey = keyIt->second;
            rec.bufferSize = bound->getSize();
            rec.bufferStride = bound->getStride();
            rec.bufferUsage = static_cast<uint32_t>(bound->getUsage());
            rec.bufferMemUsage = static_cast<uint32_t>(bound->getMemUsage());
            const uint8_t *data = bound->getStagingData();
            if (data && rec.bufferSize >= 64) {
                rec.dataAvailable = true;
                rec.dataFromStaging = true;
                rec.worldMatrix.resize(16);
                std::memcpy(rec.worldMatrix.data(), data, sizeof(float) * 16);
            } else {
                const auto writeIt = g_localUboWrites.find(bound);
                if (writeIt != g_localUboWrites.end() && writeIt->second.size() >= 16) {
                    rec.dataAvailable = true;
                    rec.dataFromStaging = false;
                    rec.worldMatrix.assign(writeIt->second.begin(), writeIt->second.begin() + 16);
                }
            }
        }
    }
    g_drawCalls.emplace_back(std::move(rec));
}

void recordUpload (uint32_t bytes) {
    initOnce();
    if ((g_mode & MODE_PERFORMANCE) == 0) return;
    g_counters[static_cast<size_t>(Counter::InstancedValidBytes)] += static_cast<double>(bytes);
    g_counters[static_cast<size_t>(Counter::InstancedUploadedBytes)] += static_cast<double>(bytes);
}

void afterCulling (const void *cullingPtr) {
    initOnce();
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

void afterCullingTrace (const void *cullingPtr, const void *rgPtr, const void *lgPtr) {
    initOnce();
    if ((g_mode & MODE_CORRECTNESS) == 0) return;
    const auto *c = static_cast<const SceneCulling *>(cullingPtr);
    const auto *rg = static_cast<const RenderGraph *>(rgPtr);
    const auto *lg = static_cast<const LayoutGraphData *>(lgPtr);
    if (!c || !rg || !lg) return;

    std::unordered_map<uint32_t, size_t> queryIndexByResult;
    for (size_t i = 0; i < g_queries.size(); ++i) {
        queryIndexByResult[g_queries[i].resultId] = i;
    }
    for (const auto &[scene, fc] : c->frustumCullings) {
        for (const auto &[key, resultId] : fc.resultIndex) {
            const auto it = queryIndexByResult.find(resultId.value);
            if (it == queryIndexByResult.end()) continue;
            auto &q = g_queries[it->second];
            if (key.camera && key.camera->getScene()) q.scene = key.camera->getScene()->getName();
            if (q.scene.empty()) q.scene = "<unnamed-scene>";
            q.light = lightName(key.light);
            q.lightLevel = key.lightLevel;
            q.castShadow = key.castShadow;
            q.probe = probeName(key.probe);
            q.probePass = key.probePass;
        }
    }
    for (size_t i = 0; i < g_queries.size(); ++i) {
        auto &q = g_queries[i];
        const std::string base = "q:" + q.scene + "|" + q.view + "|" + q.query
            + "|light:" + (q.light.empty() ? "-" : q.light)
            + "|level:" + std::to_string(q.lightLevel)
            + "|shadow:" + (q.castShadow ? "1" : "0")
            + "|probe:" + (q.probe.empty() ? "-" : q.probe)
            + "|probePass:" + (q.probePass ? "1" : "0");
        q.id = makeUniqueId(base);
    }

    std::unordered_map<uint32_t, size_t> queueIndexByTarget;
    for (const auto &[vertex, desc] : c->renderQueueQueryIndex) {
        const auto qit = queryIndexByResult.find(desc.frustumCulledResultID.value);
        if (qit == queryIndexByResult.end()) continue;
        auto &q = g_queries[qit->second];
        const auto queueVertex = rg->get_parent(vertex);
        if (queueVertex == RenderGraph::null_vertex()) continue;
        const auto &queueGraph = rg->value(Queue_{}, queueVertex);
        const std::string phase = phaseName(*lg, queueGraph.phaseID);
        const auto &sceneData = rg->value(Scene_{}, vertex);
        const uint32_t sceneFlags = static_cast<uint32_t>(sceneData.flags);
        const uint32_t cullingFlags = static_cast<uint32_t>(sceneData.cullingFlags);
        const std::string lightBounds = sceneData.shadingLight ? lightName(sceneData.shadingLight.get()) : "";
        const uint32_t target = desc.renderQueueTarget.value;
        size_t qi = static_cast<size_t>(-1);
        auto qitTarget = queueIndexByTarget.find(target);
        if (qitTarget == queueIndexByTarget.end()) {
            QueueRecord qr;
            qr.query = q.id;
            qr.view = q.view;
            qr.phase = phase;
            qr.sceneFlags = sceneFlags;
            qr.lightBounds = lightBounds;
            const std::string base = "queue:" + q.id + "|phase:" + phase + "|flags:" + std::to_string(sceneFlags)
                + "|lightBounds:" + (lightBounds.empty() ? "-" : lightBounds);
            qr.id = makeUniqueId(base);
            qi = g_queues.size();
            g_queues.emplace_back(std::move(qr));
            queueIndexByTarget.emplace(target, qi);
            if (std::find(q.consumers.begin(), q.consumers.end(), g_queues[qi].id) == q.consumers.end()) {
                q.consumers.push_back(g_queues[qi].id);
            }
        } else {
            qi = qitTarget->second;
        }
        auto &qr = g_queues[qi];
        const std::string reqBase = "req:" + q.id + "|phase:" + phase + "|flags:" + std::to_string(sceneFlags)
            + "|culling:" + std::to_string(cullingFlags) + "|queue:" + qr.id;
        RequestOut request;
        request.id = makeUniqueId(reqBase);
        request.phase = phase;
        request.sceneFlags = sceneFlags;
        request.cullingFlags = cullingFlags;
        request.queue = qr.id;
        q.requests.emplace_back(request);
        qr.requests.push_back(request.id);
    }

    for (const auto &[target, qi] : queueIndexByTarget) {
        auto &qr = g_queues[qi];
        if (target >= c->renderQueues.size()) continue;
        const auto &queue = c->renderQueues[target];
        qr.sceneFlags = static_cast<uint32_t>(queue.sceneFlags);
        g_drawQueueByPtr[&queue] = qi;

        std::unordered_map<std::string, uint32_t> drawOccurrence;
        uint32_t drawOrder = 0;
        const auto addDraws = [&](const RenderDrawQueue &drawQueue, const char *bucket) {
            for (const auto &instance : drawQueue.instances) {
                const auto *subModel = instance.subModel;
                if (!subModel) continue;
                const std::string id = modelName(subModel->getOwner());
                const uint32_t passIdx = instance.passIndex;
                const auto *pass = subModel->getPass(passIdx);
                DrawOut out;
                out.id = id;
                out.bucket = bucket;
                out.phase = qr.phase;
                out.submesh = instance.subModelIndex;
                out.pass = passIdx;
                out.order = drawOrder++;
                const std::string key = out.bucket + "|" + id + "|" + std::to_string(instance.subModelIndex)
                    + "|" + std::to_string(passIdx);
                out.occurrence = drawOccurrence[key]++;
                if (pass) {
                    out.program = pass->getProgram();
                    out.passID = static_cast<int32_t>(pass->getPassID());
                    out.phaseID = static_cast<int32_t>(pass->getPhaseID());
                    out.batchingScheme = static_cast<uint32_t>(pass->getBatchingScheme());
                }
                qr.draws.emplace_back(std::move(out));
            }
        };
        addDraws(queue.opaqueQueue, "opaque");
        addDraws(queue.transparentQueue, "transparent");

        const auto addBatches = [&](const RenderInstancingQueue &instQueue, const char *bucket) {
            std::vector<const pipeline::InstancedBuffer *> buffers;
            if (!instQueue.sortedBatches.empty()) {
                buffers.reserve(instQueue.sortedBatches.size());
                for (const auto *ib : instQueue.sortedBatches) buffers.push_back(ib);
            } else {
                buffers.reserve(instQueue.instanceBuffers.size());
                for (const auto &ib : instQueue.instanceBuffers) buffers.push_back(ib.get());
            }
            std::unordered_map<uint32_t, uint32_t> batchOccurrence;
            for (const auto *ib : buffers) {
                if (!ib) continue;
                auto &items = const_cast<pipeline::InstancedBuffer *>(ib)->getInstances();
                for (uint32_t itemIndex = 0; itemIndex < static_cast<uint32_t>(items.size()); ++itemIndex) {
                    const auto &item = items[itemIndex];
                    if (item.drawInfo.instanceCount == 0) continue;
                    auto &meta = g_batchMeta[{ib, itemIndex}];
                    if (!meta.initialized) {
                        meta.initialized = true;
                        initBatchPassMeta(meta, ib->getPass());
                    }
                    BatchRef ref;
                    ref.buffer = ib;
                    ref.itemIndex = itemIndex;
                    ref.bucket = bucket;
                    ref.phase = qr.phase;
                    ref.pass = meta.passIdx;
                    ref.order = static_cast<uint32_t>(qr.batches.size());
                    ref.instanceCount = item.drawInfo.instanceCount;
                    const uint32_t occurrence = batchOccurrence[meta.passIdx]++;
                    ref.id = "batch:" + qr.id + "|" + bucket + "|pass:" + std::to_string(meta.passIdx)
                        + "#" + std::to_string(occurrence);
                    qr.batches.emplace_back(std::move(ref));
                }
            }
        };
        addBatches(queue.opaqueInstancingQueue, "opaque");
        addBatches(queue.transparentInstancingQueue, "transparent");
    }
}

} // namespace baseline
} // namespace render
} // namespace cc

#endif // CC_USE_RENDER_BASELINE

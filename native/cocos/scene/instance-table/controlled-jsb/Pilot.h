// Include once in the controlled Windows V8 ScriptEngine translation unit.
#pragma once
#include "Protocol.h"
#include "bindings/jswrapper/SeApi.h"
#include "bindings/jswrapper/v8/HelperMacros.h"
#include "3d/assets/Mesh.h"
#include "core/scene-graph/Node.h"
#include "scene/Model.h"
#include "scene/RenderScene.h"
#include <optional>
#include <thread>
#include <typeinfo>

namespace pilot {
using Act = InstanceAction;
using Info = v8::FunctionCallbackInfo<v8::Value>;
using SI = SceneInstances;

// Keep no V8 handles or table reads across the synchronous action.
struct Call {
    std::optional<Act> op;
    RenderScene *scene{};
    Model *model{};
    cc::Node *node{};
    cc::Mesh *mesh{};
    se::Object *sw{}, *mw{};
    uint32_t lease{}, build{}, grant{}, kind{};
    uint64_t lifetime{};
    bool inStep{}, dispatched{};
};
static Call call;
static uint32_t lastGrant{};
static bool delivered{};
static int installedScript{-1};

static std::thread::id engineThread;

static void clearCall() {
    call.op.reset();
    call.scene = nullptr;
    call.model = nullptr;
    call.node = nullptr;
    call.mesh = nullptr;
    call.sw = call.mw = nullptr;
    call.grant = 0;
}

static void stop() {
    if (SI::active()) SI::stop();
    if (!call.inStep) clearCall();
}

static bool sameVM(v8::Isolate *iso) {
    if (std::this_thread::get_id() != engineThread || iso != v8::Isolate::TryGetCurrent()) return false;
    auto *vm = se::ScriptEngine::getInstance();
    return vm && vm->isValid() && !vm->isInCleanup() && vm->getVMId() == 1 &&
           vm->_getContext() == iso->GetCurrentContext();
}

// The normal JSB private objects are typed even without generated conversion
// traits. Reject a missing or differently typed wrapper before dereferencing.
template<class T>
static T *unwrap(se::Object *object) {
    if (!object) return nullptr;
    auto *p = dynamic_cast<se::TypedPrivateObject<T> *>(object->getPrivateObject());
    return p ? static_cast<T *>(p->getRaw()) : nullptr;
}

static bool begin(se::State &s) {
    const auto &args = s.args();
    auto &c = call;
    if (!SI::active() || c.op || lastGrant == UINT32_MAX || args.size() != 12 ||
        !args[0].isObject() || !args[1].isObject()) return false;
    uint32_t fields[9]{};
    for (unsigned n = 0; n < 9; ++n) {
        const auto &v = args[n + 3];
        if (!v.isNumber() || !word(v.toDouble(), fields[n])) return false;
    }
    c.sw = s.thisObject();
    c.scene = unwrap<RenderScene>(c.sw);
    const auto *state = c.scene ? SI::current(*c.scene) : nullptr;
    if (!state) return false;
    c.lifetime = state->lifetime();
    c.kind = fields[0];
    c.lease = fields[1];
    c.build = fields[2];
    Registration old{};
    const Receipt r{fields[3], fields[4], fields[5], fields[6], fields[7], fields[8]};
    if (!decode(c.kind, c.lease, c.build, c.lifetime, r, old)) return false;

    c.mw = args[0].toObject();
    c.model = unwrap<Model>(c.mw);
    c.node = unwrap<cc::Node>(args[1].toObject());
    if (!c.model || !c.node || typeid(*c.model) != typeid(Model) || !c.model->isInited() ||
        c.model->getNode() != c.node || c.model->getTransform() != c.node) return false;
    c.mesh = nullptr;
    if (!args[2].isNull()) {
        if (!args[2].isObject()) return false;
        c.mesh = unwrap<cc::Mesh>(args[2].toObject());
        if (!c.mesh) return false;
    }
    constexpr Act::Intent intents[]{Act::Intent::Attach, Act::Intent::Rebuild, Act::Intent::Detach,
                                    Act::Intent::RecycleDetached, Act::Intent::Recycle};
    c.op.emplace(*c.scene, *c.model, intents[c.kind], old);
    c.grant = ++lastGrant;
    return c.op->live();
}

template<int K>
static bool step(se::State &s) {
    auto &c = call;
    if (!c.op || !c.op->live() || c.inStep) return false;
    const auto &args = s.args();
    if constexpr (K == 0) {
        if (!args.empty() || s.thisObject() != c.mw || unwrap<Model>(c.mw) != c.model) return false;
    } else {
        if (args.size() != 1 || !args[0].isObject() || args[0].toObject() != c.mw ||
            s.thisObject() != c.sw || unwrap<RenderScene>(c.sw) != c.scene || unwrap<Model>(c.mw) != c.model)
            return false;
    }
    // Once dispatched, the original operation has run even if it stopped
    // the pilot. The caller must never retry it on the public path.
    c.inStep = c.dispatched = true;
    if constexpr (K == 0) c.op->destroyModel(*c.model);
    else if constexpr (K == 1) c.op->detach(*c.scene, *c.model);
    else c.op->attach(*c.scene, *c.model, {InstanceBuild::Source::MeshRenderer, c.model, c.node,
                                          c.mesh, c.lease, c.build});
    c.inStep = false;
    return true;
}

template<int K>
static void invoke(const Info &i) {
    auto &c = call;
    if (!c.op || !i.Data()->IsUint32() || i.Data().As<v8::Uint32>()->Value() != c.grant) return;
    if (!sameVM(i.GetIsolate()) || c.inStep) {
        stop();
        return;
    }
    if constexpr (K == 3) {
        Registration result{};
        Receipt r{};
        const bool ok = c.op->finish(i.Length() == 1 && i[0]->IsTrue(), result) &&
                        encode(result, c.kind <= 1, c.lifetime, c.lease, c.build, r);
        clearCall();
        if (!ok) {
            stop();
            return;
        }
        auto *iso = i.GetIsolate();
        v8::Local<v8::Value> values[6];
        for (unsigned n = 0; n < r.size(); ++n) values[n] = v8::Integer::NewFromUnsigned(iso, r[n]);
        i.GetReturnValue().Set(v8::Array::New(iso, values, 6));
    } else {
        c.dispatched = false;
        jsbFunctionWrapper(i, step<K>, K == 0 ? "destroy" : K == 1 ? "removeModel" : "addModel");
        if (!c.dispatched) stop();
        i.GetReturnValue().Set(c.dispatched);
    }
}

static void open(const Info &i) {
    if (!SI::active()) return;
    if (!sameVM(i.GetIsolate()) || call.op || i.Length() != 12) {
        stop();
        return;
    }
    // BigInt is converted by jsToSeValue. Reject it before any conversion.
    for (int n = 3; n < 12; ++n) {
        if (!i[n]->IsUint32()) {
            stop();
            return;
        }
    }
    jsbFunctionWrapper(i, begin, "pilot-open");
    if (!call.op || !call.op->live()) {
        stop();
        return;
    }
    auto *iso = i.GetIsolate();
    auto ctx = iso->GetCurrentContext();
    const v8::FunctionCallback callbacks[]{invoke<0>, invoke<1>, invoke<2>, invoke<3>};
    v8::Local<v8::Value> values[4];
    for (int n = 0; n < 4; ++n) {
        v8::Local<v8::Function> fn;
        if (!v8::Function::New(ctx, callbacks[n], v8::Integer::NewFromUnsigned(iso, call.grant), 1,
                               v8::ConstructorBehavior::kThrow).ToLocal(&fn)) {
            stop();
            return;
        }
        values[n] = fn;
    }
    i.GetReturnValue().Set(v8::Array::New(iso, values, 4));
}

static void halt(const Info &) { stop(); }
static void active(const Info &i) {
    if (SI::active() && !sameVM(i.GetIsolate())) stop();
    i.GetReturnValue().Set(SI::active());
}

// Only the private, pinned module receives the publication callback. Public
// JS properties retain their original data/accessor descriptors throughout.
struct BuilderPublication {
    v8::Global<v8::Object> owner;
    v8::Global<v8::Function> function;
    v8::Global<v8::Function> ordinary;
    bool closed{};
    bool admitted{};
    bool cancel{};
};
static BuilderPublication binding;

static void clearBinding() {
    binding.owner.Reset();
    binding.function.Reset();
    binding.ordinary.Reset();
    binding.closed = true;
    binding.cancel = false;
    binding.admitted = false;
    startup::revokeClientBinding();
}

static bool dataValue(v8::Local<v8::Context> ctx, v8::Local<v8::Object> obj,
                      v8::Local<v8::String> key, v8::Local<v8::Value> &value) {
    if (obj->IsProxy() || obj->HasNamedLookupInterceptor() || obj->IsModuleNamespaceObject()) return false;
    v8::Local<v8::Value> desc;
    if (!obj->GetOwnPropertyDescriptor(ctx, key).ToLocal(&desc) || !desc->IsObject()) return false;
    auto data = desc.As<v8::Object>();
    auto name = v8::String::NewFromUtf8Literal(ctx->GetIsolate(), "value");
    return data->HasOwnProperty(ctx, name).FromMaybe(false) && data->Get(ctx, name).ToLocal(&value);
}

static bool sameBinding(v8::Local<v8::Context> ctx, v8::Local<v8::Object> owner,
                        v8::Local<v8::Function> function) {
    auto *iso = ctx->GetIsolate();
    v8::Local<v8::Value> obj, fn;
    return !owner->IsProxy() && !function->IsProxy() &&
           owner->GetCreationContextChecked() == ctx && function->GetCreationContextChecked() == ctx &&
           function->ScriptId() == installedScript &&
           dataValue(ctx, ctx->Global(), v8::String::NewFromUtf8Literal(iso, "jsb"), obj) && obj == owner &&
           dataValue(ctx, owner, v8::String::NewFromUtf8Literal(iso, "buildRenderPipeline"), fn) && fn == function;
}

static void loseBinding() {
    if (!binding.function.IsEmpty()) binding.cancel = true;
    binding.closed = true;
    binding.admitted = false;
    binding.owner.Reset();
    binding.function.Reset();
    startup::revokeClientBinding();
}

// Do not try to enumerate writes in JS. Only a pre-existing non-configurable,
// non-writable own data property excludes replacement through every alias,
// including computed keys and dynamically evaluated code. Never freeze it here.
static bool constantSlot(v8::Local<v8::Context> ctx, v8::Local<v8::Object> object,
                         v8::Local<v8::String> key) {
    auto *iso = ctx->GetIsolate();
    if (object->IsProxy() || object->IsModuleNamespaceObject() || object->HasNamedLookupInterceptor() ||
        object->HasRealNamedCallbackProperty(ctx, key).FromMaybe(true)) return false;
    v8::Local<v8::Value> desc;
    if (!object->GetOwnPropertyDescriptor(ctx, key).ToLocal(&desc) || !desc->IsObject()) return false;
    auto data = desc.As<v8::Object>();
    auto isFalse = [&](v8::Local<v8::String> field) {
        v8::Local<v8::Value> value;
        return data->HasOwnProperty(ctx, field).FromMaybe(false) &&
               data->Get(ctx, field).ToLocal(&value) && value->IsFalse();
    };
    return data->HasOwnProperty(ctx, v8::String::NewFromUtf8Literal(iso, "value")).FromMaybe(false) &&
           isFalse(v8::String::NewFromUtf8Literal(iso, "configurable")) &&
           isFalse(v8::String::NewFromUtf8Literal(iso, "writable"));
}

// Publication identifies the business delegate. It is not evidence of an
// exhaustive write history. Test both slots once, before the first grant.
static void publishBuilder(const Info &args) {
    auto *iso = args.GetIsolate();
    if (binding.closed || !startup::clientPaired()) return;
    // A missed or late initial publication cannot restore this session.
    if (binding.function.IsEmpty() && startup::clientBinding()) {
        loseBinding();
        return;
    }
    if (!sameVM(iso) || args.Length() != 3 || !args[0]->IsObject() ||
        !args[1]->IsFunction() || !args[2]->IsFunction() || args[2]->IsProxy()) {
        loseBinding();
        return;
    }
    auto ctx = iso->GetCurrentContext();
    auto owner = args[0].As<v8::Object>();
    auto fn = args[1].As<v8::Function>();
    auto ordinary = args[2].As<v8::Function>();
    if (!sameBinding(ctx, owner, fn) || ordinary == fn || ordinary->ScriptId() != installedScript ||
        ordinary->GetCreationContextChecked() != ctx) {
        loseBinding();
        return;
    }
    if (!binding.function.IsEmpty()) {
        if (owner != binding.owner.Get(iso) || fn != binding.function.Get(iso)) loseBinding();
        return;
    }
    binding.owner.Reset(iso, owner);
    binding.function.Reset(iso, fn);
    binding.ordinary.Reset(iso, ordinary);
    if (constantSlot(ctx, ctx->Global(), v8::String::NewFromUtf8Literal(iso, "jsb")) &&
        constantSlot(ctx, owner, v8::String::NewFromUtf8Literal(iso, "buildRenderPipeline"))) {
        startup::publishClientBinding(installedScript);
        binding.admitted = startup::clientBinding() != 0;
    }
}

// The fallback is a separately authenticated call to the original director,
// never a cached render graph or the stale public function. Without a
// publication, invoke the ordinary property with normal getter semantics.
static bool buildClient(uint64_t &generation) noexcept {
    auto *iso = v8::Isolate::TryGetCurrent();
    if (!iso || !sameVM(iso) || call.inStep || call.op || installedScript <= 0) return false;
    v8::HandleScope scope(iso);
    v8::TryCatch caught(iso);
    auto ctx = iso->GetCurrentContext();
    if (!binding.function.IsEmpty() && !sameBinding(ctx, binding.owner.Get(iso), binding.function.Get(iso)))
        loseBinding();
    if (binding.cancel) {
        binding.cancel = false;
        return false;
    }
    v8::Local<v8::Function> builder;
    if (!binding.function.IsEmpty()) {
        // Preserve a fresh ordinary build even for a valid publication
        // without write coverage. Never upgrade it on a later same-value write.
        if (binding.admitted) {
            generation = startup::clientBinding();
            if (!generation) {
                loseBinding();
                binding.cancel = false;
                return false;
            }
        }
        builder = binding.function.Get(iso);
    } else if (!binding.ordinary.IsEmpty()) {
        builder = binding.ordinary.Get(iso);
    } else {
        binding.closed = true;
        v8::Local<v8::Value> obj, fn;
        if (!ctx->Global()->Get(ctx, v8::String::NewFromUtf8Literal(iso, "jsb")).ToLocal(&obj) ||
            !obj->IsObject() || !obj.As<v8::Object>()->Get(ctx,
                v8::String::NewFromUtf8Literal(iso, "buildRenderPipeline")).ToLocal(&fn) || !fn->IsFunction())
            return false;
        builder = fn.As<v8::Function>();
    }
    const bool ok = !builder->Call(ctx, v8::Undefined(iso), 0, nullptr).IsEmpty();
    if (!sameVM(iso) || !startup::clientPaired()) return false;
    if (binding.cancel || (generation && generation != startup::clientBinding()) ||
        (!binding.function.IsEmpty() && !sameBinding(ctx, binding.owner.Get(iso), builder))) {
        loseBinding();
        binding.cancel = false; // this build is the affected graph
        return false;
    }
    return ok && !caught.HasCaught();
}

static bool install(v8::Local<v8::Context> ctx, int id, v8::Local<v8::Value> factory) {
    auto *iso = ctx->GetIsolate();
    if (delivered || !SI::active() || !sameVM(iso) || !factory->IsFunction() || factory->IsProxy() ||
        factory.As<v8::Function>()->ScriptId() != id || factory.As<v8::Function>()->GetCreationContextChecked() != ctx)
        return false;
    delivered = true;
    const bool client = startup::clientPaired();
    const int count = client ? 4 : 3;
    const v8::FunctionCallback functions[]{open, halt, active, publishBuilder};
    v8::Local<v8::Value> args[4];
    for (int n = 0; n < count; ++n) {
        v8::Local<v8::Function> fn;
        if (!v8::Function::New(ctx, functions[n], {}, 0, v8::ConstructorBehavior::kThrow).ToLocal(&fn)) return false;
        args[n] = fn;
    }
    v8::Local<v8::Value> result;
    installedScript = id;
    if (!factory.As<v8::Function>()->Call(ctx, v8::Undefined(iso), count, args).ToLocal(&result) ||
        !result->IsTrue() || !sameVM(iso) || (client && !startup::installClientBuild(&buildClient))) {
        if (client) clearBinding();
        installedScript = -1;
        return false;
    }
    if (client) se::ScriptEngine::getInstance()->addBeforeCleanupHook([] {
        clearBinding();
        installedScript = -1;
    });
    return true;
}
} // namespace pilot

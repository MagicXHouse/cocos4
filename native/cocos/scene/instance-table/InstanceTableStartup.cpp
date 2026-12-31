#include "InstanceTableStartup.h"

#if CC_USE_RENDER_INSTANCE_TABLE

namespace cc::scene::instanceTableStartup {
namespace {

Status decision{};
thread_local bool bootstrapThread{};
ClientBuilderCheck clientCheck{};
ClientBuild clientBuild{};
thread_local int clientModule{};
thread_local uint64_t publication{};

Reason validateStartup(const Bootstrap &local, const Agreement &peer, bool client) noexcept {
    const auto &expected = local.expected;
    if (expected.mode == Mode::Off || peer.mode == Mode::Off) {
        return Reason::ExplicitOff;
    }
    if (!local.historyProvenClear) {
        return Reason::HistoryUnproven;
    }
    if (!local.scriptStarted) {
        return Reason::ScriptNotReady;
    }
    if (!local.registrationSucceeded) {
        return Reason::RegistrationFailed;
    }
    if (!local.identitiesTrusted) {
        return Reason::UntrustedIdentity;
    }
    if (!expected.confirmed || !peer.confirmed) {
        return Reason::Unconfirmed;
    }
    if (expected.protocol != PROTOCOL_VERSION || peer.protocol != expected.protocol) {
        return Reason::Protocol;
    }
    if (expected.productPair == 0 || peer.productPair != expected.productPair) {
        return Reason::Product;
    }
    const bool candidate = expected.mode == Mode::Candidate;
    if (client != (expected.productPair == CLIENT_PRODUCT)) return Reason::Product;
    if (client && !candidate && expected.mode != Mode::Verify) return Reason::ModeMismatch;
#if !defined(_WIN32) || !defined(CC_USE_VULKAN) || defined(CC_SERVER_MODE) || \
    !defined(CC_S3_PAIRED_DIRECT_VULKAN) || !CC_S3_PAIRED_DIRECT_VULKAN
    if (client) return Reason::BuildUnsupported;
#endif
#if !defined(CC_SERVER_MODE)
    if (candidate && !client) return Reason::BuildUnsupported;
#endif
    const auto capability = client ? CLIENT_CAMERA_CAPABILITY :
                            candidate ? NATIVE_CAMERA_CAPABILITY : STARTUP_CAPABILITY;
    if (expected.capabilities != capability || peer.capabilities != expected.capabilities) {
        return Reason::Capability;
    }
    if (!expected.compiled || !peer.compiled) {
        return Reason::BuildUnsupported;
    }
    if ((!candidate && expected.mode != Mode::Maintain && expected.mode != Mode::Verify) || peer.mode != expected.mode) {
        return Reason::ModeMismatch;
    }
    if (expected.scope != Scope::StaticModels || peer.scope != expected.scope) {
        return Reason::ScopeMismatch;
    }
    if (!local.singleThread) {
        return Reason::ThreadUnproven;
    }
    if (!local.singleImplementation) {
        return Reason::ImplementationUnproven;
    }
    if (!local.ordinaryScene) {
        return Reason::UnsupportedScene;
    }
    if (!local.pipelineSupported) {
        return Reason::UnsupportedPipeline;
    }
    if (local.octree != Octree::Disabled) {
        return Reason::OctreeNotDisabled;
    }
    return Reason::None;
}

} // namespace

bool onBootstrapThread() noexcept {
    return bootstrapThread;
}

Status status() noexcept {
    return decision;
}

bool clientPaired() noexcept {
    return clientCheck && decision.active();
}

bool trustedClientBuilder(const void *builder) noexcept {
    return onBootstrapThread() && clientPaired() && builder && clientCheck(builder);
}

bool installClientBuild(ClientBuild callback) noexcept {
    if (!callback || clientBuild || !onBootstrapThread() || !clientPaired()) return false;
    clientBuild = callback;
    return true;
}

bool buildClientGraph(uint64_t &generation) noexcept {
    generation = 0;
    return onBootstrapThread() && clientPaired() && clientBuild && clientBuild(generation);
}

bool bindClientModule(ClientBuilderCheck host, int script) noexcept {
    if (!onBootstrapThread() || !clientPaired() || clientBuild || host != clientCheck ||
        clientModule || publication || script <= 0) return false;
    clientModule = script;
    return true;
}

void publishClientBinding(int script) noexcept {
    if (!publication && script > 0 && script == clientModule && onBootstrapThread() && clientPaired())
        publication = static_cast<uint64_t>(script);
}

void revokeClientBinding() noexcept {
    publication = UINT64_MAX; // one VM, one irreversible revocation
}

uint64_t clientBinding() noexcept {
    return publication == UINT64_MAX ? 0 : publication;
}

static bool decide(const Bootstrap &local, const Agreement &peer, bool client, ClientBuilderCheck check) noexcept {
    if (decision.state != State::Undecided) {
        return false;
    }
    const Reason rejection = client && !check ? Reason::Unconfirmed : validateStartup(local, peer, client);
    if (rejection != Reason::None) {
        decision = {State::Disabled, rejection};
        return false;
    }
    clientCheck = check;
    bootstrapThread = true;
    decision.state = local.expected.mode == Mode::Candidate ? State::Candidate :
                     local.expected.mode == Mode::Maintain ? State::Maintain : State::Verify;
    return true;
}

bool decideAtBootstrap(const Bootstrap &local, const Agreement &peer) noexcept {
    return decide(local, peer, false, nullptr);
}

bool decideClientAtBootstrap(const Bootstrap &local, const Agreement &peer, ClientBuilderCheck check) noexcept {
    return decide(local, peer, true, check);
}

void closeWindow() noexcept {
    if (decision.state == State::Undecided) {
        decision = {State::Disabled, Reason::WindowClosed};
    }
}

void stop(Reason cause) noexcept {
    if (decision.active()) {
        decision = {State::Stopped, cause == Reason::None ? Reason::SupportLost : cause};
    }
}

} // namespace cc::scene::instanceTableStartup
#endif

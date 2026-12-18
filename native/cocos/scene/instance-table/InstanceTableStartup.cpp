#include "InstanceTableStartup.h"

#if CC_USE_RENDER_INSTANCE_TABLE

namespace cc::scene::instanceTableStartup {
namespace {

Status decision{};

Reason validateStartup(const Bootstrap &local, const Agreement &peer) noexcept {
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
    if (expected.capabilities != STARTUP_CAPABILITY || peer.capabilities != expected.capabilities) {
        return Reason::Capability;
    }
    if (!expected.compiled || !peer.compiled) {
        return Reason::BuildUnsupported;
    }
    if ((expected.mode != Mode::Maintain && expected.mode != Mode::Verify) || peer.mode != expected.mode) {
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

Status status() noexcept {
    return decision;
}

bool decideAtBootstrap(const Bootstrap &local, const Agreement &peer) noexcept {
    if (decision.state != State::Undecided) {
        return false;
    }
    const Reason rejection = validateStartup(local, peer);
    if (rejection != Reason::None) {
        decision = {State::Disabled, rejection};
        return false;
    }
    decision.state = local.expected.mode == Mode::Maintain ? State::Maintain : State::Verify;
    return true;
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

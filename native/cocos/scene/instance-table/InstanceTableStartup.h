#pragma once

#include "base/RenderInstanceTableConfig.h"

#if CC_USE_RENDER_INSTANCE_TABLE
#include <cstdint>

namespace cc::scene::instanceTableStartup {

// Internal, single engine thread. Unspecified inputs never authorize startup.
enum class State : uint8_t { Undecided, Disabled, Maintain, Verify, Stopped };
enum class Mode : uint8_t { Unknown, Off, Maintain, Verify };
enum class Scope : uint8_t { Unknown, StaticModels };
enum class Octree : uint8_t { Unknown, Disabled, Enabled };

enum class Reason : uint8_t {
    None,
    WindowClosed,
    ExplicitOff,
    HistoryUnproven,
    ScriptNotReady,
    RegistrationFailed,
    UntrustedIdentity,
    Unconfirmed,
    Protocol,
    Product,
    Capability,
    BuildUnsupported,
    ModeMismatch,
    ScopeMismatch,
    ThreadUnproven,
    ImplementationUnproven,
    UnsupportedScene,
    UnsupportedPipeline,
    OctreeNotDisabled,
    SupportLost
};

struct Status {
    State state{State::Undecided};
    Reason reason{Reason::None};

    bool active() const noexcept {
        return state == State::Maintain || state == State::Verify;
    }
};

// Only the current protocol and its exact capability set are understood.
inline constexpr uint32_t PROTOCOL_VERSION = 1;
inline constexpr uint32_t STARTUP_CAPABILITY = 1;

struct Agreement {
    uint32_t protocol{};
    uint64_t productPair{};
    uint32_t capabilities{};
    bool compiled{};
    Mode mode{Mode::Unknown};
    Scope scope{Scope::Unknown};
    bool confirmed{};
};

// Only the controlled bootstrap supplies these facts, never the requesting peer.
struct Bootstrap {
    Agreement expected{};
    bool historyProvenClear{};
    bool scriptStarted{};
    bool registrationSucceeded{};
    bool identitiesTrusted{};
    bool singleThread{};
    bool singleImplementation{};
    bool ordinaryScene{};
    bool pipelineSupported{};
    Octree octree{Octree::Unknown};
};

Status status() noexcept;

// Before releasing any participating work, the bootstrap must decide once or
// close the window, even when there is no request. Only a first activation succeeds.
[[nodiscard]] bool decideAtBootstrap(const Bootstrap &local, const Agreement &peer) noexcept;
void closeWindow() noexcept;

// Call before the unsupported effect. Repeated requests alone are not a loss.
void stop(Reason cause) noexcept;

} // namespace cc::scene::instanceTableStartup
#endif

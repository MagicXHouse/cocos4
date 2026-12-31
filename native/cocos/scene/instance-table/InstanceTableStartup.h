#pragma once

#include "base/RenderInstanceTableConfig.h"

#if CC_USE_RENDER_INSTANCE_TABLE
#include <cstdint>

namespace cc::scene::instanceTableStartup {

// Internal, single engine thread. Unspecified inputs never authorize startup.
enum class State : uint8_t { Undecided, Disabled, Maintain, Verify, Stopped, Candidate };
enum class Mode : uint8_t { Unknown, Off, Maintain, Verify, Candidate };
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
        return state == State::Maintain || state == State::Verify || state == State::Candidate;
    }
};

// Only the current protocol and its exact capability set are understood.
inline constexpr uint32_t PROTOCOL_VERSION = 2;
inline constexpr uint32_t STARTUP_CAPABILITY = 1;
// A separate, paired Native agreement. Existing Maintain/Verify peers
// cannot opt into single-route submission, even by changing a local flag.
inline constexpr uint32_t NATIVE_CAMERA_CAPABILITY = 3;
// Reserved for the paired single-thread Windows JSB host. Old peers cannot
// select this path by changing the requested mode or the server capability.
inline constexpr uint64_t CLIENT_PRODUCT = 301301;
inline constexpr uint32_t CLIENT_CAMERA_CAPABILITY = 5;
using ClientBuilderCheck = bool (*)(const void *) noexcept;
bool onBootstrapThread() noexcept;
bool clientPaired() noexcept;
bool trustedClientBuilder(const void *builder) noexcept;

// Paired host only. Zero means a fresh business build with no table grant.
using ClientBuild = bool (*)(uint64_t &generation) noexcept;
bool installClientBuild(ClientBuild callback) noexcept;
bool buildClientGraph(uint64_t &generation) noexcept;
// Only the native compiler of the selected, authenticated module can bind
// its V8 script to this host. A registration alone grants no camera access.
bool bindClientModule(ClientBuilderCheck host, int script) noexcept;
void publishClientBinding(int script) noexcept;
void revokeClientBinding() noexcept;
uint64_t clientBinding() noexcept;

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
[[nodiscard]] bool decideClientAtBootstrap(const Bootstrap &local, const Agreement &peer,
                                           ClientBuilderCheck check) noexcept;
void closeWindow() noexcept;

// Call before the unsupported effect. Repeated requests alone are not a loss.
void stop(Reason cause) noexcept;

} // namespace cc::scene::instanceTableStartup
#endif

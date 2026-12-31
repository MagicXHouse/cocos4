// Isolated executable. Every scenario starts in a fresh process.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>

#if CC_USE_RENDER_INSTANCE_TABLE
    #include "scene/instance-table/InstanceTableStartup.h"
    #include "scene/instance-table/InstanceTable.h"
namespace startup = cc::scene::instanceTableStartup;
startup::Status readFromOtherUnit() noexcept;
#endif

namespace {
const char *scenario = nullptr;

[[noreturn]] void fail(const char *expression, int line) {
    std::fprintf(stderr, "FIRST DIFF %s line=%d expected %s\n", scenario, line, expression);
    std::exit(3);
}
#define CHECK(expr) ((expr) ? (void)0 : fail(#expr, __LINE__))

bool named(const char *value) {
    return std::strcmp(scenario, value) == 0;
}

// Count only the old calls and optional accesses, never startup or reporting.
struct Business {
    int calls{};
    int sequence{};
    int errorToken{41};

    int invoke(int argument, bool throws) {
        ++calls;
        CHECK(argument == (throws ? 23 : 17));
        sequence = sequence * 10 + 1;
        if (throws) {
            sequence = sequence * 10 + 3;
            throw &errorToken;
        }
        sequence = sequence * 10 + 2;
        return argument * 3;
    }
};

struct Access {
    int reads{};
    int bridges{};
    int captures{};
    int tables{};
    int allocations{};
    int events{};
    int relations{};

#if CC_USE_RENDER_INSTANCE_TABLE
    int property(int value) { ++reads; return value; }
    void bridge(int value) { ++bridges; CHECK(value > 0); }
    void inspect(int value) {
        bridge(property(value));
        const auto original = &Business::invoke;
        ++captures;
        CHECK(original != nullptr);
        cc::scene::InstanceTable table;
        CHECK(table.isUsable());
        ++tables;
        void *memory = ::operator new(16);
        ++allocations;
        ::operator delete(memory);
        ++events;
        ++relations;
    }
#endif
};

int route(Business &business, Access &access, int argument, bool throws) {
#if CC_USE_RENDER_INSTANCE_TABLE
    if (startup::status().active()) {
        access.inspect(argument);
    }
#else
    (void)access;
#endif
    return business.invoke(argument, throws);
}

void exercise(bool guarded, int perCall) {
    Business business;
    Access access;
    auto checkAccess = [&](int expected) {
        CHECK(access.reads == expected && access.bridges == expected && access.captures == expected);
        CHECK(access.tables == expected && access.allocations == expected);
        CHECK(access.events == expected && access.relations == expected);
    };
    auto call = [&](int argument, bool throws) {
        return guarded ? route(business, access, argument, throws) : business.invoke(argument, throws);
    };
    const int result = call(17, false);
    CHECK(result == 51 && business.calls == 1 && business.sequence == 12);
    checkAccess(perCall);
    bool propagated = false;
    try {
        (void)call(23, true);
    } catch (int *token) {
        propagated = token == &business.errorToken;
    }
    CHECK(propagated && business.calls == 2 && business.sequence == 1213);
    std::printf("old=%s args=17,23 calls=%d order=%d return=%d sameException=%d "
                "extra[read,bridge,capture,table,alloc,event,history]=%d,%d,%d,%d,%d,%d,%d\n",
                guarded ? "guard" : "pure", business.calls, business.sequence, result, int(propagated),
                access.reads, access.bridges, access.captures, access.tables,
                access.allocations, access.events, access.relations);
    checkAccess(perCall * 2);
}

#if CC_USE_RENDER_INSTANCE_TABLE
using namespace cc::scene::instanceTableStartup;

// Simulated pair. Trusted local evidence and peer input are separate values.
Bootstrap trusted(Mode mode) {
    return {{2, 0x42A0B1, 1, true, mode, Scope::StaticModels, true},
            true, true, true, true, true, true, true, true, Octree::Disabled};
}

Agreement request(Mode mode) {
    return {2, 0x42A0B1, 1, true, mode, Scope::StaticModels, true};
}

void expect(State state, Reason reason) {
    const auto actual = status();
    const auto other = readFromOtherUnit();
    std::printf("expect=%u/%u actual=%u/%u witness=%u/%u active=%d\n",
                unsigned(state), unsigned(reason), unsigned(actual.state), unsigned(actual.reason),
                unsigned(other.state), unsigned(other.reason), int(actual.active()));
    CHECK(actual.state == state && actual.reason == reason);
    CHECK(other.state == state && other.reason == reason);
    CHECK(actual.active() == (state == State::Maintain || state == State::Verify));
}

bool submit(Mode mode) {
    return decideAtBootstrap(trusted(mode), request(mode));
}

void locked(Reason reason) {
    expect(State::Disabled, reason);
    CHECK(!submit(Mode::Maintain));
    CHECK(!submit(Mode::Verify));
    stop(Reason::UnsupportedPipeline);
    closeWindow();
    expect(State::Disabled, reason);
    std::puts("retry=both_rejected");
}

void selectOnce(Mode mode, State state) {
    CHECK(submit(mode));
    expect(state, Reason::None);
    CHECK(!submit(mode));
    CHECK(!submit(mode == Mode::Maintain ? Mode::Verify : Mode::Maintain));
    CHECK(!submit(Mode::Off));
    CHECK(!decideAtBootstrap({}, {}));
    closeWindow();
    expect(state, Reason::None);
    std::puts("repeat=denied change=denied invalidRepeat=denied");
}

// No native entry is available in an old library. This guard belongs to
// the test bootstrap. It does not pretend to read state from such a library.
void unavailableLibrary(bool unknown) {
    using Entry = decltype(&decideAtBootstrap);
    bool sealed = false;
    int calls = 0;
    auto attempt = [&](Entry entry, bool known) {
        if (sealed) return false;
        sealed = true;
        if (!known || !entry) return false;
        ++calls;
        return entry(trusted(Mode::Maintain), request(Mode::Maintain));
    };
    CHECK(!attempt(unknown ? &decideAtBootstrap : nullptr, !unknown));
    CHECK(!attempt(&decideAtBootstrap, true));
    CHECK(sealed && calls == 0);
    std::printf("adapter=Disabled reason=%s nativeCalls=0 retry=denied\n",
                unknown ? "UnknownInterface" : "NoInterface");
}

void late() {
    // The bootstrap seals before releasing work. Old operations know only the list.
    closeWindow();
    expect(State::Disabled, Reason::WindowClosed);
    struct Legacy {
        bool root{};
        unsigned leases{};
        unsigned writes{};
        int *item{};
        void constructRoot() { root = true; }
        void lease() { ++leases; }
        void writeEvidence() { ++writes; }
        void add(int &model) { CHECK(!item); item = &model; }
        void remove(int &model) { CHECK(item == &model); item = nullptr; }
    } old;
    int model = 1;
    std::printf("timeline=seal");
    if (named("G3-root")) {
        old.constructRoot();
        CHECK(old.root && !old.leases && !old.writes);
        std::printf(">Root");
    } else if (named("G3-lease")) {
        old.lease();
        CHECK(!old.root && old.leases == 1 && !old.writes);
        std::printf(">lease");
    } else if (named("G3-evidence")) {
        old.writeEvidence();
        CHECK(!old.root && !old.leases && old.writes == 1);
        std::printf(">evidence");
    } else if (named("G3-empty-again")) {
        old.add(model);
        CHECK(old.item == &model);
        std::printf(">+A[1]");
        old.remove(model);
        std::printf(">-A[0]");
    } else {
        CHECK(named("G3-sealed"));
    }
    CHECK(old.item == nullptr);
    std::puts(">request list=0");
    locked(Reason::WindowClosed);
}

void rejectMismatch() {
    auto local = trusted(Mode::Maintain);
    auto peer = request(Mode::Maintain);
    Reason expected = Reason::None;
    if (named("G2-old-package")) {
        peer = {};
        expected = Reason::Unconfirmed;
    } else if (named("G2-no-capability")) {
        peer.capabilities = 0;
        expected = Reason::Capability;
    } else if (named("G2-unknown-capability")) {
        peer.capabilities = 2;
        expected = Reason::Capability;
    } else if (named("G2-both-invalid-capability")) {
        local.expected.capabilities = peer.capabilities = 3;
        expected = Reason::Capability;
    } else if (named("G2-no-local-capability")) {
        local.expected.capabilities = 0;
        expected = Reason::Capability;
    } else if (named("G2-no-compile")) {
        peer.compiled = false;
        expected = Reason::BuildUnsupported;
    } else if (named("G2-no-local-compile")) {
        local.expected.compiled = false;
        expected = Reason::BuildUnsupported;
    } else if (named("G2-neither-compiled")) {
        local.expected.compiled = peer.compiled = false;
        expected = Reason::BuildUnsupported;
    } else if (named("G2-no-confirm")) {
        peer.confirmed = false;
        expected = Reason::Unconfirmed;
    } else if (named("G2-no-local-confirm")) {
        local.expected.confirmed = false;
        expected = Reason::Unconfirmed;
    } else if (named("G2-protocol")) {
        peer.protocol = 1;
        expected = Reason::Protocol;
    } else if (named("G2-both-old-protocol")) {
        local.expected.protocol = peer.protocol = 1;
        expected = Reason::Protocol;
    } else if (named("G2-both-invalid-protocol")) {
        local.expected.protocol = peer.protocol = 99;
        expected = Reason::Protocol;
    } else if (named("G2-product")) {
        peer.productPair = 0x42A0B2;
        expected = Reason::Product;
    } else if (named("G2-both-missing-product")) {
        local.expected.productPair = peer.productPair = 0;
        expected = Reason::Product;
    } else if (named("G2-mode")) {
        peer.mode = Mode::Verify;
        expected = Reason::ModeMismatch;
    } else if (named("G2-both-invalid-mode")) {
        local.expected.mode = peer.mode = static_cast<Mode>(255);
        expected = Reason::ModeMismatch;
    } else if (named("G2-missing-mode")) {
        peer.mode = Mode::Unknown;
        expected = Reason::ModeMismatch;
    } else if (named("G2-scope")) {
        peer.scope = Scope::Unknown;
        expected = Reason::ScopeMismatch;
    } else if (named("G2-both-invalid-scope")) {
        local.expected.scope = peer.scope = static_cast<Scope>(9);
        expected = Reason::ScopeMismatch;
    } else if (named("G2-script")) {
        local.scriptStarted = false;
        expected = Reason::ScriptNotReady;
    } else if (named("G2-registration")) {
        local.registrationSucceeded = false;
        expected = Reason::RegistrationFailed;
    } else if (named("G2-identity")) {
        local.identitiesTrusted = false;
        expected = Reason::UntrustedIdentity;
    } else if (named("G2-thread")) {
        local.singleThread = false;
        expected = Reason::ThreadUnproven;
    } else if (named("G2-implementation")) {
        local.singleImplementation = false;
        expected = Reason::ImplementationUnproven;
    } else if (named("G2-scene")) {
        local.ordinaryScene = false;
        expected = Reason::UnsupportedScene;
    } else if (named("G2-pipeline")) {
        local.pipelineSupported = false;
        expected = Reason::UnsupportedPipeline;
    } else if (named("G2-tree-on")) {
        local.octree = Octree::Enabled;
        expected = Reason::OctreeNotDisabled;
    } else if (named("G2-tree-unknown")) {
        local.octree = Octree::Unknown;
        expected = Reason::OctreeNotDisabled;
    } else if (named("G2-tree-invalid")) {
        local.octree = static_cast<Octree>(255);
        expected = Reason::OctreeNotDisabled;
    } else {
        fail("known mismatch", __LINE__);
    }
    CHECK(!decideAtBootstrap(local, peer));
    locked(expected);
}

void loseSupport(Mode mode, State state, Reason first, Reason second) {
    selectOnce(mode, state);
    exercise(true, 1);
    // The isolated host signals the loss before applying the simulated change.
    auto host = trusted(mode);
    stop(first);
    expect(State::Stopped, first);
    if (first == Reason::OctreeNotDisabled) {
        host.octree = Octree::Enabled;
    } else {
        host.pipelineSupported = false;
    }
    CHECK(host.octree == Octree::Enabled || !host.pipelineSupported);
    std::puts("after-first-loss");
    exercise(true, 0);
    stop(second);
    expect(State::Stopped, first);
    host.pipelineSupported = true;
    host.octree = Octree::Disabled;
    struct Epoch {
        const char *name;
        unsigned frame;
        char scene;
    };
    constexpr Epoch epochs[] = {{"support-restored", 1, 'S'}, {"next-frame", 2, 'S'}, {"new-scene", 2, 'U'}};
    for (const auto &step : epochs) {
        std::printf("%s frame=%u scene=%c\n", step.name, step.frame, step.scene);
        CHECK(!decideAtBootstrap(host, request(mode)));
        CHECK(!submit(mode == Mode::Maintain ? Mode::Verify : Mode::Maintain));
        closeWindow();
        expect(State::Stopped, first);
        exercise(true, 0);
    }
}

void runEnabled() {
    if (named("G2-old-library") || named("G2-unknown-interface")) {
        unavailableLibrary(named("G2-unknown-interface"));
        return;
    }
    expect(State::Undecided, Reason::None);
    if (named("G1-no-request")) {
        closeWindow();
        locked(Reason::WindowClosed);
    } else if (named("G1-off")) {
        CHECK(!submit(Mode::Off));
        locked(Reason::ExplicitOff);
    } else if (named("G1-maintain")) {
        selectOnce(Mode::Maintain, State::Maintain);
    } else if (named("G1-verify")) {
        selectOnce(Mode::Verify, State::Verify);
    } else if (std::strncmp(scenario, "G2-", 3) == 0) {
        rejectMismatch();
    } else if (named("G3-history")) {
        auto local = trusted(Mode::Verify);
        local.historyProvenClear = false;
        CHECK(!decideAtBootstrap(local, request(Mode::Verify)));
        locked(Reason::HistoryUnproven);
    } else if (std::strncmp(scenario, "G3-", 3) == 0) {
        late();
    } else if (named("G4-runtime-off")) {
        CHECK(!submit(Mode::Off));
        expect(State::Disabled, Reason::ExplicitOff);
        exercise(true, 0);
    } else if (named("G4-no-request")) {
        closeWindow();
        expect(State::Disabled, Reason::WindowClosed);
        exercise(true, 0);
    } else if (named("G4-rejected")) {
        auto local = trusted(Mode::Verify);
        local.octree = Octree::Unknown;
        CHECK(!decideAtBootstrap(local, request(Mode::Verify)));
        expect(State::Disabled, Reason::OctreeNotDisabled);
        exercise(true, 0);
    } else if (named("G4-stopped")) {
        CHECK(submit(Mode::Maintain));
        stop(Reason::UnsupportedPipeline);
        expect(State::Stopped, Reason::UnsupportedPipeline);
        exercise(true, 0);
    } else if (named("G4-active")) {
        CHECK(submit(Mode::Verify));
        expect(State::Verify, Reason::None);
        exercise(true, 1);
    } else if (named("G5-maintain")) {
        loseSupport(Mode::Maintain, State::Maintain, Reason::OctreeNotDisabled, Reason::UnsupportedPipeline);
    } else if (named("G5-verify")) {
        loseSupport(Mode::Verify, State::Verify, Reason::UnsupportedPipeline, Reason::OctreeNotDisabled);
    } else {
        fail("known case", __LINE__);
    }
}
#endif
} // namespace

int main(int argc, char **argv) {
    if (argc != 2) return 2;
    scenario = argv[1];
    std::printf("CASE %s\n", scenario);
    if (named("G4-pure")) {
#if CC_USE_RENDER_INSTANCE_TABLE
        startup::closeWindow();
#endif
        exercise(false, 0);
    } else {
#if CC_USE_RENDER_INSTANCE_TABLE
        runEnabled();
#else
        CHECK(named("G4-compiled-out"));
        exercise(true, 0);
#endif
    }
    std::puts("PASS");
    return 0;
}

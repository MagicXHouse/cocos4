// Run each case in a fresh process, with and without CC_SERVER_MODE.
#include "scene/instance-table/InstanceTableStartup.h"
#include <cstdio>
#include <string>
#include <thread>

using namespace cc::scene::instanceTableStartup;

#define REQUIRE(test) do { if (!(test)) { std::printf("line %d: %s\n", __LINE__, #test); return 1; } } while (false)

int main(int argc, char **argv) {
    REQUIRE(argc == 2);
    const std::string name(argv[1]);
    Agreement peer{2, 301202, 3, true, Mode::Candidate, Scope::StaticModels, true};
    Bootstrap local{peer, true, true, true, true, true, true, true, true, Octree::Disabled};
    auto &expected = local.expected;
    auto reason = Reason::None;
    if (name == "BothOld") {
        peer.capabilities = expected.capabilities = 1;
        reason = Reason::Capability;
    } else if (name == "OldPeer") {
        peer.capabilities = 1;
        reason = Reason::Capability;
    } else if (name == "OldHost") {
        expected.capabilities = 1;
        reason = Reason::Capability;
    } else if (name == "Excess") {
        peer.capabilities = expected.capabilities = 7;
        reason = Reason::Capability;
    } else if (name == "OtherMode") {
        peer.mode = Mode::Verify;
        reason = Reason::ModeMismatch;
    } else if (name == "VerifyThree" || name == "MaintainThree") {
        peer.mode = expected.mode = name == "VerifyThree" ? Mode::Verify : Mode::Maintain;
        reason = Reason::Capability;
    } else if (name == "WrongProtocol") {
        peer.protocol = expected.protocol = 3;
        reason = Reason::Protocol;
    } else if (name == "NoThread") {
        local.singleThread = false;
        reason = Reason::ThreadUnproven;
    } else if (name == "Late") {
        closeWindow();
        reason = Reason::WindowClosed;
    } else {
        REQUIRE(name == "Candidate");
    }
#ifndef CC_SERVER_MODE
    if (expected.mode == Mode::Candidate && reason != Reason::Protocol && reason != Reason::WindowClosed) {
        reason = Reason::BuildUnsupported;
    }
#endif
    const bool accepted = decideAtBootstrap(local, peer);
    std::printf("%s accepted=%d state=%u reason=%u\n", argv[1], accepted, unsigned(status().state), unsigned(status().reason));
    REQUIRE(accepted == (reason == Reason::None));
    REQUIRE(status().reason == reason && status().active() == accepted);
    REQUIRE(status().state == (accepted ? State::Candidate : State::Disabled));
    REQUIRE(onBootstrapThread() == accepted);
    bool other = true;
    std::thread worker([&] { other = onBootstrapThread(); });
    worker.join();
    REQUIRE(!other);
    if (accepted) {
        stop(Reason::SupportLost);
        REQUIRE(status().state == State::Stopped && !status().active());
    }
    REQUIRE(!decideAtBootstrap(local, peer) && !status().active());
    return 0;
}

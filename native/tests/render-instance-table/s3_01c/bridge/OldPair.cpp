#include "InstanceTableStartup.h"
#include <iostream>
#include <string>

// Build against the unmodified HEAD startup sources in a separate executable.
// Keep the product identical to isolate rejection of the protocol number.
int main(int argc, char **argv) {
    using namespace cc::scene::instanceTableStartup;
    static_assert(PROTOCOL_VERSION == 1);
    if (argc != 3) return 3;
    const unsigned host = std::stoul(argv[1]), package = std::stoul(argv[2]);
    Bootstrap b{};
    b.expected = {host,301202,1,true,Mode::Maintain,Scope::StaticModels,true};
    b.historyProvenClear = b.scriptStarted = b.registrationSucceeded = b.identitiesTrusted = true;
    b.singleThread = b.singleImplementation = b.ordinaryScene = b.pipelineSupported = true;
    b.octree = Octree::Disabled;
    auto peer = b.expected;
    peer.protocol = package;
    const bool ok = decideAtBootstrap(b,peer);
    closeWindow();
    const auto state = status();
    const bool expected = host == 1 && package == 1;
    std::cout << "lib=1 host=" << host << " package=" << package << " expected=" << expected
              << " accepted=" << ok << " state=" << unsigned(state.state) << " reason=" << unsigned(state.reason) << '\n';
    if (ok != expected || state.active() != expected ||
        (ok ? state.state != State::Maintain : state.reason != Reason::Protocol || state.state != State::Disabled)) return 2;
    std::cout << "PASS old library boundary\n";
}

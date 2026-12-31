#include "scene/instance-table/controlled-jsb/Protocol.h"
#include <iostream>
#include <limits>
#include <string>

using namespace pilot;
namespace boot = cc::scene::instanceTableStartup;
boot::Status readFromOtherUnit() noexcept;
static_assert(boot::PROTOCOL_VERSION == 2 && PRODUCT == 301202 && boot::STARTUP_CAPABILITY == 1);
constexpr uint32_t N = UINT32_MAX;
static unsigned checks;
#define CHECK(x) do { ++checks; if (!(x)) { std::cerr << "FIRST line=" << __LINE__ << " expected=" << #x << "\n"; return 2; } } while (0)

struct Example { uint64_t value; uint32_t low, high; };
constexpr Example samples[]{
    {0,0,0}, {1,1,0}, {4294967295ULL,N,0}, {4294967296ULL,0,1}, {4294967297ULL,1,1},
    {9007199254740991ULL,N,2097151}, {9007199254740992ULL,0,2097152},
    {9007199254740993ULL,1,2097152}, {UINT64_MAX,N,N}
};

int wire() {
    Registration restored{};
    Receipt out{};
    const Receipt first{0,0,N,0,0,0}, detached{17,0,N,0,0,0}, stat{17,31,0,1,0,0};
    CHECK(decode(0,3,1,17,first,restored));
    CHECK(!restored.lifetime && !restored.specialSerial && restored.handle.slot == N);
    CHECK(decode(0,3,2,17,detached,restored));
    CHECK(decode(3,3,2,17,detached,restored));
    CHECK(encode({},false,17,3,2,out) && out == detached);
    CHECK(!decode(3,3,2,17,first,restored));
    CHECK(!decode(2,3,2,17,detached,restored));
    CHECK(!decode(0,3,2,17,stat,restored));
    CHECK(!decode(3,3,2,17,stat,restored));
    const Registration live{17,3,2,{31,0,1},0};
    CHECK(encode(live,true,17,3,2,out) && out == stat);
    CHECK(!encode(live,false,17,3,2,out));
    CHECK(!encode(live,true,18,3,2,out) && !encode(live,true,17,4,2,out) && !encode(live,true,17,3,1,out));
    CHECK(!decode(1,3,1,17,stat,restored) && !decode(1,0,2,17,stat,restored));
    CHECK(!decode(2,3,0,17,stat,restored) && !decode(5,3,2,17,stat,restored));
    CHECK(!decode(2,3,2,18,stat,restored) && !decode(2,3,2,0,stat,restored));
    CHECK(!decode(2,3,2,4294967296ULL,stat,restored));
    CHECK(!encode({17,3,2,{4294967296ULL,0,1},0},true,17,3,2,out));
    CHECK(!encode({},false,4294967296ULL,3,2,out));
    for (const auto &s : samples) {
        const Receipt r{17,0,N,0,s.low,s.high};
        CHECK(serialOf(r) == s.value);
        const Registration special{17,3,2,{},s.value};
        CHECK(encode(special,true,17,3,2,out) == (s.value != 0));
        if (s.value) CHECK(out == r);
        CHECK(shape(r,true) == (s.value != 0) && shape(r,false) == (s.value == 0));
        for (unsigned k : {1U,2U,4U}) {
            CHECK(decode(k,3,2,17,r,restored) == (s.value != 0));
            if (s.value) {
                CHECK(restored.specialSerial == s.value && restored.lifetime == 17);
                CHECK(restored.lease == 3 && restored.build == (k == 1 ? 1U : 2U));
                CHECK(!restored.handle.tableId && restored.handle.slot == N && !restored.handle.generation);
            }
            CHECK(decode(k,3,2,17,stat,restored));
            CHECK(restored.handle.tableId == 31 && restored.handle.slot == 0 && restored.handle.generation == 1 && !restored.specialSerial);
        }
        const Receipt mixed{17,31,0,1,s.low,s.high};
        CHECK(shape(mixed,true) == (s.value == 0));
        CHECK(encode({17,3,2,{31,0,1},s.value},true,17,3,2,out) == (s.value == 0));
        std::cout << "serial=" << s.value << " low=" << s.low << " high=" << s.high
                  << " actual=" << serialOf(r) << " special=" << shape(r,true) << '\n';
    }
    for (auto r : {Receipt{17,0,0,0,1,0}, Receipt{0,0,N,0,1,0}, Receipt{17,0,N,1,1,0},
                   Receipt{17,31,N,1,0,0}, Receipt{17,31,0,0,0,0}, Receipt{17,0,0,1,0,0}}) {
        CHECK(!shape(r,true) && !shape(r,false) && !decode(1,3,2,17,r,restored));
    }
    uint32_t value = 42;
    for (double d : {-0.0,-1.0,1.25,4294967296.0,std::numeric_limits<double>::infinity(),
                     -std::numeric_limits<double>::infinity(),std::numeric_limits<double>::quiet_NaN()})
        CHECK(!word(d,value) && value == 42);
    for (uint32_t n : {0U,1U,N}) CHECK(word(n,value) && value == n);

    // Round-trip the actual old receipt before early revocation. Reusing the
    // address and kind cannot make a stale serial the current receipt.
    ScenePreparation::Group group;
    ScenePreparation scene(group,17);
    int model = 0, other = 0;
    constexpr auto empty = ScenePreparation::Kind::EmptyNull;
    constexpr uint64_t one = 9007199254740993ULL;
    CHECK(scene.added(0,empty,&model,one));
    CHECK(encode({17,3,1,{},one},true,17,3,1,out));
    CHECK(decode(1,3,2,17,out,restored));
    uint64_t lost = 0;
    CHECK(!scene.revoke(0,empty,&model,&lost));
    CHECK(!scene.revoke(0,empty,&other,&restored.specialSerial));
    CHECK(scene.revoke(0,empty,&model,&restored.specialSerial));
    CHECK(scene.added(0,empty,&model,one+1));
    CHECK(!scene.revoke(0,empty,&model,&restored.specialSerial));
    CHECK(encode({17,3,2,{},one+1},true,17,3,2,out));
    CHECK(decode(2,3,2,17,out,restored));
    CHECK(scene.revoke(0,empty,&model,&restored.specialSerial));
    CHECK(scene.added(0,ScenePreparation::Kind::Static,&model,0));
    CHECK(scene.revoke(0,ScenePreparation::Kind::Static,&model,nullptr));
    scene.close();
    std::cout << "PASS wire checks=" << checks << " stale=denied dropped=denied actual-revoke=ok\n";
    return 0;
}

int main(int argc, char **argv) {
    if (argc == 1) return wire();
    if (argc != 4) return 3;
    using namespace boot;
    const std::string name = argv[1];
    Bootstrap b{};
    const auto requested = name == "Off" ? Mode::Off : name == "Verify" ? Mode::Verify : Mode::Maintain;
    b.expected = {name == "old" ? 1U : 2U,301202,1,true,requested,Scope::StaticModels,true};
    b.historyProvenClear = b.scriptStarted = b.registrationSucceeded = b.identitiesTrusted = true;
    b.singleThread = b.singleImplementation = b.ordinaryScene = b.pipelineSupported = true;
    b.octree = Octree::Disabled;
    Agreement peer{};
    const bool parsed = parsePeer(argv[2],peer);
    const bool accepted = parsed && decideAtBootstrap(b,peer);
    closeWindow();
    const auto state = status(), witness = readFromOtherUnit();
    const std::string want = argv[3];
    std::cout << "parsed=" << parsed << " accepted=" << accepted << " state=" << unsigned(state.state)
              << " reason=" << unsigned(state.reason) << " witness=" << unsigned(witness.state) << '\n';
    CHECK(parsed == (want != "format"));
    CHECK(accepted == (want == "accept") && accepted == state.active());
    CHECK(state.state == witness.state && state.reason == witness.reason);
    if (accepted) CHECK(state.state == (name == "Verify" ? State::Verify : State::Maintain));
    else {
        CHECK(state.state == State::Disabled);
        const Reason cause = want == "format" ? Reason::WindowClosed : want == "off" ? Reason::ExplicitOff :
            want == "protocol" ? Reason::Protocol : want == "product" ? Reason::Product :
            want == "mode" ? Reason::ModeMismatch : Reason::Capability;
        CHECK(state.reason == cause);
    }
    CHECK(!decideAtBootstrap(b,peer));
    std::cout << "PASS pair\n";
    return 0;
}

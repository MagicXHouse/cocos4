// Replay the numeric suffix of the second issue recorded by ControllerTests.cjs.
// The three object arguments and receiver are checked there. No V8 emulation.
#include "scene/instance-table/controlled-jsb/Protocol.h"
#include <iostream>
#include <string>
#include <vector>

using namespace pilot;
using Words = std::vector<uint32_t>;
using Kind = ScenePreparation::Kind;
#define CHECK(x) do { if (!(x)) { std::cerr << "FIRST line=" << __LINE__ << " expected=" << #x << '\n'; return 2; } } while (0)

int main(int argc, char **argv) {
    Words input;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg(argv[i]);
        uint32_t n{};
        const auto *end = arg.data() + arg.size();
        const auto r = std::from_chars(arg.data(),end,n);
        CHECK(r.ec == std::errc{} && r.ptr == end);
        input.push_back(n);
    }
    const Words expected{1,1,2,17,0,UINT32_MAX,0,1,2097152};
    CHECK(input == expected);
    ScenePreparation::Group group;
    ScenePreparation scene(group,17);
    int live = 1, other = 1;
    constexpr uint64_t serial = 9007199254740993ULL;
    CHECK(scene.added(0,Kind::EmptyNull,&live,serial));
    auto apply = [&](const Words &args, int *owner) -> std::string {
        // Arity is checked by the harness at the simulated JSB boundary.
        if (args.size() != 9) return "arity";
        Registration old{};
        if (!decode(args[0],args[1],args[2],17,{args[3],args[4],args[5],args[6],args[7],args[8]},old))
            return "decode";
        if (old.lease != 1 || old.build != 1 || old.lifetime != 17) return "identity";
        std::cout << "decoded=" << old.specialSerial << '\n';
        return scene.revoke(0,Kind::EmptyNull,owner,&old.specialSerial) ? "revoked" : "registration";
    };
    CHECK(apply(Words(input.begin(),input.end()-2),&live) == "arity");
    auto bad = input;
    bad.push_back(0);
    CHECK(apply(bad,&live) == "arity");
    bad = input;
    bad[3] = 18;
    CHECK(apply(bad,&live) == "decode");
    bad = input;
    bad[7] = bad[8] = 0;
    CHECK(apply(bad,&live) == "decode");
    bad = input;
    bad[7] = 0; // previous nonzero serial differs by only one
    CHECK(apply(bad,&live) == "registration");
    CHECK(apply(input,&other) == "registration");
    CHECK(apply(input,&live) == "revoked");
    CHECK(apply(input,&live) == "registration");
    CHECK(scene.added(0,Kind::Static,&live,0));
    CHECK(apply(input,&live) == "registration");
    CHECK(scene.revoke(0,Kind::Static,&live,nullptr));
    scene.close();
    std::cout << "PASS original once, stale/dropped/wrong owner/duplicate denied, static replacement accepted\n";
}

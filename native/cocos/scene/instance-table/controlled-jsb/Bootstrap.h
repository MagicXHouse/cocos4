// Private host adapter, included beside the signed Fixture.h in ScriptEngine.cpp.
#pragma once
#include "Pilot.h"
#include <windows.h>
#include <bcrypt.h>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <utility>
#pragma comment(lib, "bcrypt.lib")

namespace pilot {
namespace fs = std::filesystem;
using StatusFn = decltype(&startup::status);
static std::string pendingSource;
static std::string selectedModule;

inline constexpr char RESOURCE_SET[] = "8bc68eeda43e5dcab348daae4ad12e1270f7c9928e1a8ceea7075a03162f81d6";
inline constexpr char ORIGINAL_ENGINE[] = "0d2df78581ecc9026cc8b8d3d64083a41cb6453cb390c8b2e243b0464b1ddfde";
inline constexpr char ORIGINAL_APP[] = "1fefc150b44ace717db259f3a736da364636f313d7c2b103f70f2b4e20e23e37";
inline constexpr char ENGINE_NAME[] = "src/cocos-js/_virtual_cc-DYiBCcjw.js";

static bool digestMatches(std::string_view bytes, const char *pin) {
    if (!pin || std::strlen(pin) != 64 || bytes.empty() || bytes.size() > UINT32_MAX) return false;
    BCRYPT_ALG_HANDLE alg{};
    unsigned char digest[32]{};
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return false;
    const auto rc = BCryptHash(alg, nullptr, 0, reinterpret_cast<PUCHAR>(const_cast<char *>(bytes.data())),
                               static_cast<ULONG>(bytes.size()), digest, sizeof(digest));
    BCryptCloseAlgorithmProvider(alg, 0);
    if (rc != 0) return false;
    constexpr char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < sizeof(digest); ++i) {
        if (pin[i * 2] != hex[digest[i] >> 4] || pin[i * 2 + 1] != hex[digest[i] & 15]) return false;
    }
    return true;
}

static bool checkedFile(const fs::path &path, const char *pin, std::string *keep = nullptr) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    const auto n = static_cast<std::streamoff>(in.tellg());
    if (n <= 0 || n > INT32_MAX) return false;
    std::string bytes(static_cast<size_t>(n), '\0');
    if (!in.seekg(0).read(bytes.data(), n) || !digestMatches(bytes, pin)) return false;
    if (keep) *keep = std::move(bytes);
    return true;
}

// Only a function compiled in the pinned controller/module, in this VM,
// may open the graph-building scope. No JS invocation during native reads.
static bool trustedBuilder(const void *builder) noexcept {
    auto *iso = v8::Isolate::TryGetCurrent();
    if (!iso || !delivered || installedScript <= 0 || call.op || call.inStep) return false;
    v8::HandleScope scope(iso);
    if (!builder || !sameVM(iso) || !startup::clientBinding() || binding.function.IsEmpty()) return false;
    auto obj = static_cast<const se::Object *>(builder)->_getJSObject();
    return !obj.IsEmpty() && obj == binding.function.Get(iso) &&
           sameBinding(iso->GetCurrentContext(), binding.owner.Get(iso), binding.function.Get(iso));
}

// The isolated launcher verifies the *entire* resource and binary set against
// its independently frozen manifest. No game-provided activation interface.
static bool bootstrap(const char *firstPath, std::thread::id mainThread, StatusFn gameStatus,
                      StatusFn fixtureStatus, const char *compiledPackagePin,
                      startup::Mode compiledClient = startup::Mode::Off) {
    using namespace startup;
    if (status().state != State::Undecided) return false;
    struct Window {
        ~Window() { closeWindow(); }
    } window;
    const char *mode = std::getenv("S2_MODE");
    const char *resources = std::getenv("S2_P2_PACKAGE");
    const char *image = std::getenv("S3C_IMAGE_SHA256");
    if (!mode || !resources || !image || std::strcmp(resources, RESOURCE_SET) ||
        !firstPath || std::strcmp(firstPath, "jsb-adapter/web-adapter.js") ||
        gameStatus != &status || fixtureStatus != &status || std::this_thread::get_id() != mainThread) return false;
    const bool client = compiledClient != Mode::Off;
    const Mode requested = client && !std::strcmp(mode, "Candidate") ? Mode::Candidate :
                           !std::strcmp(mode, "Verify") ? Mode::Verify :
                           !std::strcmp(mode, "Maintain") ? Mode::Maintain : Mode::Off;
    if (requested == Mode::Off || (client && requested != compiledClient)) return false;
    auto *script = se::ScriptEngine::getInstance();
    if (!script || !script->isValid() || script->isInCleanup() || script->getVMId() != 1) return false;
    auto *iso = v8::Isolate::TryGetCurrent();
    if (!iso) return false;
    const se::AutoHandleScope scope;
    engineThread = mainThread;
    if (!sameVM(iso)) return false;
    wchar_t path[32768]{};
    const DWORD len = GetModuleFileNameW(nullptr, path, 32768);
    if (!len || len >= 32768) return false;
    const fs::path executable(path);
    const auto dir = executable.parent_path();
    std::string package;
    if (!checkedFile(executable, image) ||
        !checkedFile(dir / "Resources" / ENGINE_NAME, ORIGINAL_ENGINE) ||
        !checkedFile(dir / "Resources/application.js", ORIGINAL_APP) ||
        !checkedFile(dir / "S3Pair.js", compiledPackagePin, &package) ||
        package.find('\0') != std::string::npos) return false;

    // Evaluate only the peer's registration check before the first script.
    // Compile the exact remaining bytes now and deliver those bytes once.
    constexpr std::string_view marker = "// END S3 PEER\n";
    const auto at = package.find(marker);
    if (!at || at == std::string::npos || at + marker.size() >= package.size()) return false;
    const auto body = at + marker.size();
    v8::TryCatch trap(iso);
    v8::Local<v8::String> source;
    if (!v8::String::NewFromUtf8(iso, package.data() + body, v8::NewStringType::kNormal,
                                 static_cast<int>(package.size() - body)).ToLocal(&source) ||
        v8::Script::Compile(iso->GetCurrentContext(), source).IsEmpty()) return false;
    package[at] = '\0';
    se::Value reply;
    Agreement peer{};
    if (!script->evalString(package.c_str(), static_cast<uint32_t>(at), &reply, "S3/private-peer.js") ||
        !reply.isString() || !parsePeer(reply.toString(), peer) || !sameVM(iso)) return false;
    package.erase(0, body);
    Bootstrap facts{};
    facts.expected = {PROTOCOL_VERSION, client ? CLIENT_PRODUCT : PRODUCT,
                      client ? CLIENT_CAMERA_CAPABILITY : STARTUP_CAPABILITY, true, requested, Scope::StaticModels, true};
    facts.historyProvenClear = status().state == State::Undecided;
    facts.scriptStarted = facts.registrationSucceeded = facts.identitiesTrusted = true;
    facts.singleThread = facts.singleImplementation = true;
    // Restricted to the signed, single-scene, non-octree fixture above.
    facts.ordinaryScene = facts.pipelineSupported = true;
    facts.octree = startup::Octree::Disabled;
    if (client) {
        if (!decideClientAtBootstrap(facts, peer, &trustedBuilder)) return false;
        script->addBeforeCleanupHook([] {
            selectedModule.clear();
            installedScript = -1;
            stop();
        });
    } else if (!decideAtBootstrap(facts, peer)) {
        return false;
    }
    pendingSource.swap(package);
    return true;
}

// Called only for the exact module, after the signed host has also checked
// the original source supplied to V8 against its Off pin.
static bool selectSource(v8::Isolate *iso, v8::MaybeLocal<v8::String> &source) {
    if (!SI::active()) return true;
    if (delivered || pendingSource.empty() || !sameVM(iso)) {
        stop();
        return false;
    }
    source = v8::String::NewFromUtf8(iso, pendingSource.data(), v8::NewStringType::kNormal,
                                     static_cast<int>(pendingSource.size()));
    if (startup::clientPaired() && !source.IsEmpty()) selectedModule.swap(pendingSource);
    std::string{}.swap(pendingSource);
    if (source.IsEmpty()) stop();
    return !source.IsEmpty();
}
// Called only for the one module substituted by selectSource in the
// signed host. Compile the exact authenticated bytes in this VM. Neither
// a subsequent eval nor a cached or dynamically loaded script can claim it.
static v8::MaybeLocal<v8::Script> compileSelected(v8::Local<v8::Context> ctx,
                                                  v8::Local<v8::String> source,
                                                  v8::ScriptOrigin *origin) {
    auto *iso = ctx->GetIsolate();
    std::string expected;
    expected.swap(selectedModule);
    if (delivered || expected.empty() || !sameVM(iso) || ctx != iso->GetCurrentContext()) return {};
    v8::String::Utf8Value actual(iso, source);
    if (!*actual || std::string_view(*actual, actual.length()) != expected) return {};
    v8::Local<v8::Script> script;
    if (!v8::Script::Compile(ctx, source, origin).ToLocal(&script) ||
        !startup::bindClientModule(&trustedBuilder, script->GetUnboundScript()->GetId())) return {};
    return script;
}
} // namespace pilot

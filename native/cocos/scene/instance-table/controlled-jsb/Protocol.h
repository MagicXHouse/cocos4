#pragma once

#include "../SceneInstances.h"
#include <array>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace pilot {
using namespace cc::scene;
namespace startup = cc::scene::instanceTableStartup;
using Receipt = std::array<uint32_t, 6>;
inline constexpr uint32_t PRODUCT = 301202;
static_assert(startup::PROTOCOL_VERSION == 2 && startup::STARTUP_CAPABILITY == 1);

inline bool word(double x, uint32_t &value) noexcept {
    if (!std::isfinite(x) || std::signbit(x) || x > UINT32_MAX || std::trunc(x) != x) return false;
    value = static_cast<uint32_t>(x);
    return true;
}

inline uint64_t serialOf(const Receipt &r) noexcept {
    return (uint64_t{r[5]} << 32U) | r[4];
}

inline bool shape(const Receipt &r, bool attached) noexcept {
    const bool empty = !r[1] && r[2] == UINT32_MAX && !r[3];
    if (!attached) return empty && !serialOf(r);
    if (!r[0]) return false;
    if (empty) return serialOf(r) != 0;
    return r[1] && r[2] != UINT32_MAX && r[3] && !serialOf(r);
}

// A detached receipt retains the scene lifetime for RecycleDetached. A
// first Attach has no lifetime yet. The original lease/build stay separate.
inline bool decode(uint32_t kind, uint32_t lease, uint32_t build, uint64_t lifetime,
                   const Receipt &r, Registration &out) noexcept {
    if (kind > 4 || !lease || !build || (kind == 1 && build == 1) ||
        !lifetime || lifetime > UINT32_MAX || (kind != 0 && r[0] != lifetime) ||
        !shape(r, kind != 0 && kind != 3)) return false;
    out = {r[0], lease, build - (kind == 1), {r[1], r[2], r[3]}, serialOf(r)};
    return true;
}

inline bool encode(const Registration &result, bool attached, uint64_t lifetime,
                   uint32_t lease, uint32_t build, Receipt &out) noexcept {
    const auto &h = result.handle;
    if (!lifetime || lifetime > UINT32_MAX || h.tableId > UINT32_MAX || !lease || !build) return false;
    if (attached) {
        if (result.lifetime != lifetime || result.lease != lease || result.build != build) return false;
    } else if (result.lifetime || result.lease || result.build) {
        return false;
    }
    const Receipt words{static_cast<uint32_t>(lifetime), static_cast<uint32_t>(h.tableId), h.slot, h.generation,
                        static_cast<uint32_t>(result.specialSerial), static_cast<uint32_t>(result.specialSerial >> 32U)};
    if (!shape(words, attached)) return false;
    out = words;
    return true;
}

// The peer is the evaluated prelude of the authenticated JS package.
// Parse its fields independently of the local request.
inline bool parsePeer(std::string_view text, startup::Agreement &out) noexcept {
    using namespace startup;
    Agreement peer{};
    const auto take = [&text](auto &value) {
        const auto slash = text.find('/');
        if (!slash || slash == std::string_view::npos || text.front() == '0') return false;
        const char *end = text.data() + slash;
        const auto parsed = std::from_chars(text.data(), end, value);
        if (parsed.ec != std::errc{} || parsed.ptr != end) return false;
        text.remove_prefix(slash + 1);
        return true;
    };
    if (!take(peer.protocol) || !take(peer.productPair) || !take(peer.capabilities)) return false;
    constexpr std::string_view scope = "compiled/static/receipt6/";
    if (text.substr(0, scope.size()) != scope) return false;
    text.remove_prefix(scope.size());
    const bool client = peer.productPair == CLIENT_PRODUCT;
    if (client && (peer.protocol != PROTOCOL_VERSION || peer.capabilities != CLIENT_CAMERA_CAPABILITY)) return false;
    peer.mode = text == "Verify" ? Mode::Verify :
                client && text == "Candidate" ? Mode::Candidate :
                !client && text == "Maintain" ? Mode::Maintain : Mode::Unknown;
    if (peer.mode == Mode::Unknown) return false;
    peer.compiled = peer.confirmed = true;
    peer.scope = Scope::StaticModels;
    out = peer;
    return true;
}
} // namespace pilot

#pragma once

#include "ScenePreparation.h"

namespace cc::scene {

// One independently scanned query. The graph owns the array and indexes it by frustum result.
// Only values survive the published read. The array index is the old position.
// Lifetime and table are common to the query. Specials never acquire a handle.
class CameraHandoff final {
public:
    using Kind = ScenePreparation::Kind;
    struct Entry {
        uint64_t token{}; // generation:slot for Static, otherwise the attach serial
        Kind kind{Kind::Unknown};
        bool visible{};
        bool inFrustum{}; // Dense test only. LOD and specials run after endRead.
    };

    bool allocate(size_t count) noexcept {
        if (_started || count > UINT32_MAX || count > PTRDIFF_MAX / sizeof(Entry)) return false;
        if (count) {
            _items.reset(new (std::nothrow) Entry[count]);
            if (!_items) return false;
        }
        _started = true;
        _count = static_cast<uint32_t>(count);
        return true;
    }

    bool stage(const ScenePreparation::Identity &id, bool inFrustum = false) noexcept {
        if (!_items || _published || id.position >= _count || !id.lifetime ||
            _items[id.position].kind != Kind::Unknown) return false;
        if (_seen && id.lifetime != _life) return false;
        _life = id.lifetime;
        if (id.kind == Kind::Static) {
            const auto h = id.handle;
            if (id.specialSerial || !h.tableId || !h.generation || h.slot == UINT32_MAX ||
                (_table && h.tableId != _table)) return false;
            _table = h.tableId;
            _items[id.position] = {encode(h.slot, h.generation), id.kind, false, inFrustum};
        } else {
            if ((id.kind != Kind::EmptyNull && id.kind != Kind::EmptyZero && id.kind != Kind::Excluded) ||
                !id.specialSerial || id.handle.tableId || id.handle.generation || id.handle.slot != UINT32_MAX) return false;
            _items[id.position] = {id.specialSerial, id.kind};
        }
        ++_seen;
        return true;
    }

    // Called only on success of the enclosing sample, including endRead.
    void publish(uint64_t lifetime, uint64_t revision) noexcept {
        _published = _started && _seen == _count && lifetime && (!_seen || _life == lifetime) &&
                     revision != UINT64_MAX;
        _life = lifetime;
        _revision = revision;
    }

    bool published() const noexcept { return _published; }
    const Entry &entry(uint32_t position) const noexcept { return _items[position]; }
    uint32_t size() const noexcept { return _count; }

    void sky() noexcept {
        if (_sky || _accepted) _published = false;
        _sky = true;
    }
    void accept(size_t position) noexcept {
        if (!_published || position >= _count || position < _next) {
            _published = false;
            return;
        }
        _items[position].visible = true;
        _next = static_cast<uint32_t>(position + 1);
        ++_accepted;
    }

    // Invalidate even when the caller rejects the batch before resolving it.
    void resetComparison() noexcept {
        _matched = false;
        _first = UINT32_MAX;
    }

    // Re-resolve from the protected old list, never from a copied owner.
    // Walk sparse credentials once in old order, including invisible positions.
    // No output is exposed until the entire ordered comparison succeeds.
    template<class Owners, class Models>
    bool compare(const ScenePreparation &prep, const InstanceTable &table, uint64_t tableId,
                 const Owners &owners, const std::vector<ScenePreparation::Key> &keys,
                 const std::vector<Kind> &kinds, const Models &legacy, const void *skybox) noexcept {
        resetComparison();
        if (!_published || !_life || prep._lifetime != _life || prep._group.revision() != _revision ||
            !table.isUsable() || table.isBusy() || prep._count != _count || owners.size() != _count ||
            keys.size() != _count || kinds.size() != _count || (_table && _table != tableId) ||
            legacy.size() != size_t(_accepted) + _sky ||
            (_sky && (!skybox || legacy[0] != skybox))) return false;
        uint32_t special = 0;
        size_t output = _sky;
        for (uint32_t i = 0; i != _count; ++i) {
            const auto &entry = _items[i];
            const auto &key = keys[i];
            const void *owner = owners[i];
            if (!owner || entry.kind != kinds[i]) return mismatch(i);
            if (entry.kind == Kind::Static) {
                if (entry.token != encode(key.slot, key.generation) ||
                    !table.matchesOwner({_table, key.slot, key.generation}, owner)) return mismatch(i);
            } else {
                if (special >= prep._specialCount || key.slot != UINT32_MAX || key.generation) return mismatch(i);
                const auto &s = prep._specials[special++];
                if (s.position != i || s.owner != owner || s.serial != entry.token || s.kind != entry.kind) return mismatch(i);
            }
            if (entry.visible && (output >= legacy.size() || legacy[output++] != owner)) return mismatch(i);
        }
        _matched = output == legacy.size() && special == prep._specialCount && prep._group.revision() == _revision;
        return _matched;
    }

    uint32_t firstMismatch() const noexcept { return _first; }
    uint32_t accepted() const noexcept { return _accepted; }
    uint64_t bytes() const noexcept { return uint64_t(_count) * sizeof(Entry); }

    // Diagnostics only, after a successful comparison. Never emit a prefix
    // of a rejected query as accepted identities.
    template<class Emit>
    void ordered(Emit emit) const noexcept {
        if (!_matched) return;
        if (_sky) emit(_life, UINT32_MAX, Kind::Unknown, uint64_t{}, uint64_t{});
        for (uint32_t i = 0; i < _count; ++i) {
            const auto &item = _items[i];
            if (item.visible) emit(_life, i, item.kind, item.kind == Kind::Static ? _table : 0, item.token);
        }
    }

private:
    static uint64_t encode(uint32_t slot, uint32_t generation) noexcept {
        return (uint64_t(generation) << 32U) | slot;
    }
    bool mismatch(uint32_t i) noexcept {
        _first = i;
        return false;
    }
    std::unique_ptr<Entry[]> _items;
    uint64_t _life{}, _table{}, _revision{};
    uint32_t _count{}, _seen{}, _accepted{}, _next{}, _first{UINT32_MAX};
    bool _started{}, _published{}, _sky{}, _matched{};
};

} // namespace cc::scene

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <utility>
#include <vector>

#include "PreparationCoverage.h"

namespace cc::scene {

// One per protected scene. Only the synchronous mutation path changes the
// columns and the owning list. No owner is retained here for a static row.
class ScenePreparation final {
public:
    using Kind = PreparationCoverage::Kind;
    struct Key { uint32_t slot{UINT32_MAX}; uint32_t generation{}; };

    // Shared by the single engine thread. The caller starts every query run
    // with reuse=false. A different scene, an edit or a break in protection
    // invalidates the last successful run. Never store a ticket or a pointer.
    class Group final {
    public:
        Group() noexcept : _revision(0), _sampling(0) {}
        Group(const Group &) = delete;
        Group &operator=(const Group &) = delete;
        void interrupt() noexcept {
            _lifetime = 0;
            if (_revision != EXHAUSTED) ++_revision;
        }
        uint64_t revision() const noexcept { return _revision == EXHAUSTED ? UINT64_MAX : _revision; }
    private:
        friend class ScenePreparation;
        uint64_t _lifetime{};
        uint64_t _tableId{};
        // Share the existing sampling word. Fail closed instead of wrapping.
        static constexpr uint64_t EXHAUSTED = UINT64_MAX >> 1U;
        uint64_t _revision : 63;
        uint64_t _sampling : 1;
    };

    struct Storage {
        uint64_t mapRequired{}, mapCapacity{}, specialBytes{}, specialCapacity{};
        uint64_t peakCapacity{}, specialMoved{}, specialWritten{};
    };

    ScenePreparation(Group &group, uint64_t lifetime) noexcept : _group(group), _lifetime(lifetime) {}
    ScenePreparation(const ScenePreparation &) = delete;
    ScenePreparation &operator=(const ScenePreparation &) = delete;

    Storage storage() const noexcept {
        Storage result;
        result.peakCapacity = _peakCapacity;
        result.specialMoved = _specialMoved;
        result.specialWritten = _specialWritten;
        result.mapRequired = sizeof(uint32_t) * uint64_t(_count - _specialCount);
        result.mapCapacity = sizeof(uint32_t) * uint64_t(_mapCapacity);
        result.specialBytes = sizeof(Special) * uint64_t(_specialCount);
        result.specialCapacity = sizeof(Special) * uint64_t(_specialCapacity);
        return result;
    }

    // Only after the authoritative list has appended a previously detached
    // owner. Allocate here, outside the entire protected sampling interval.
    [[nodiscard]] bool added(std::size_t position, Kind kind, const void *owner, uint64_t specialSerial) noexcept {
        _group.interrupt();
        if (!_lifetime || !owner || position != _count || _count == UINT32_MAX) return false;
        if (kind == Kind::Static) {
            if (specialSerial || !grow(_rowToOld, _mapCapacity, _count - _specialCount, 0)) return false;
        } else {
            if (!special(kind) || specialSerial <= _lastSerial ||
                !grow(_specials, _specialCapacity, _specialCount, _specialCount)) return false;
            _specials[_specialCount++] = {owner, specialSerial, _count, kind};
            _specialWritten += sizeof(Special);
            _lastSerial = specialSerial;
        }
        ++_count;
        return true;
    }

    // Called once, before release. Early revocation runs inside the action
    // that owns the pending list erase. No sample can observe that interval.
    // Only an ordinary public removal has no prior credential.
    [[nodiscard]] bool revoke(std::size_t position, Kind kind, const void *owner,
                              const uint64_t *expectedSerial) noexcept {
        _group.interrupt();
        if (!owner || position >= _count) return false;
        uint32_t i = _specialCount;
        if (i && position <= _specials[i - 1].position) {
            const auto *first = _specials.get();
            const auto *it = std::lower_bound(first, first + i, position,
                [](const Special &s, std::size_t p) { return s.position < p; });
            i = static_cast<uint32_t>(it - first);
        }
        const bool found = i < _specialCount && _specials[i].position == position;
        if (kind == Kind::Static) {
            if (found || (expectedSerial && *expectedSerial)) return false;
        } else {
            if (!found || !special(kind)) return false;
            const auto &entry = _specials[i];
            if (entry.owner != owner || entry.kind != kind ||
                (expectedSerial && entry.serial != *expectedSerial)) return false;
            --_specialCount;
            _specialMoved += uint64_t(_specialCount - i) * sizeof(Special);
        }
        for (uint32_t j = i; j < _specialCount; ++j) {
            if (found) _specials[j] = _specials[j + 1];
            --_specials[j].position;
            _specialWritten += sizeof(uint32_t);
        }
        if (found) {
            _specials[_specialCount] = {};
            _specialWritten += sizeof(Special);
        }
        --_count;
        return true;
    }

    void close() noexcept {
        _group.interrupt();
        _lifetime = 0;
        _rowToOld.reset();
        _specials.reset();
        _count = _specialCount = _mapCapacity = _specialCapacity = 0;
    }

    // Produced only inside the current sample's published read. No pointer
    // escapes the protected list. A special item has no table handle or row.
    struct Identity {
        uint64_t lifetime{};
        uint64_t specialSerial{};
        InstanceTable::Handle handle{};
        uint32_t position{};
        uint32_t row{UINT32_MAX};
        Kind kind{Kind::Unknown};
    };

    // Fresh query entry. Reuse in sample() is only a sampling acknowledgement:
    // a second independent consumer always needs its own publication. The
    // read projection is bound to these same protected views, with no second
    // set of owner/key arguments. No result can be committed until true.
    template<class Owners, class ReadFields, class Consume, class Metrics>
    [[nodiscard]] bool sampleForRead(InstanceTable &table, uint64_t tableId, uint64_t lifetime,
                                     const Owners &owners, const std::vector<Key> &keys,
                                     const std::vector<Kind> &kinds, ReadFields readFields,
                                     Consume consume, Metrics &stats) noexcept {
        static_assert(noexcept(consume(std::declval<const InstanceTable::ReadTicket &>(),
                                       std::declval<const Identity &>())));
        if (!lifetime || lifetime != _lifetime) {
            _group.interrupt();
            return false;
        }
        const auto handoff = [&](const InstanceTable::ReadTicket &ticket, uint32_t) noexcept {
            const auto emit = [&](const Identity &item) noexcept { return consume(ticket, item); };
            return visitRead(table, ticket, lifetime, owners, keys, kinds, emit);
        };
        return sample(table, tableId, owners, keys, kinds, false, readFields, handoff, stats);
    }

    // Trusted, non-reentrant projections only. The owner view borrows the
    // actual list. Its order and both columns must be protected until return.
    // readFields runs only for a verified live list owner. verify runs under
    // the one published ticket and cannot retain it.
    template<class Owners, class ReadFields, class Verify, class Metrics>
    [[nodiscard]] bool sample(InstanceTable &table, uint64_t tableId, const Owners &owners,
                              const std::vector<Key> &keys, const std::vector<Kind> &kinds, bool reuse,
                              ReadFields readFields, Verify verify, Metrics &stats) noexcept {
        static_assert(noexcept(readFields(owners[0], std::declval<InstanceTable::Data &>())));
        static_assert(noexcept(verify(std::declval<const InstanceTable::ReadTicket &>(), uint32_t{})));
        // All list edits interrupt the group, including same-size replacement
        // and special-only changes that leave the table version untouched.
        if (_group._sampling) {
            _group.interrupt();
            return false;
        }
        const bool consecutive = reuse && _group._lifetime == _lifetime && _group._tableId == tableId;
        // A second publication alone does not invalidate stable identities.
        _group._lifetime = 0;
        if (!_lifetime || !table.isUsable() || table.isBusy() || owners.size() != _count ||
            keys.size() != _count || kinds.size() != _count || _specialCount > _count ||
            _count - _specialCount > _mapCapacity) {
            _group.interrupt();
            return false;
        }
        ++stats.requests;
        if (consecutive) {
            _group._lifetime = _lifetime;
            return true;
        }

        // The current group is also a synchronous interruption guard. Its
        // reuse key becomes valid only on a completely successful return.
        struct Attempt {
            Group &group;
            bool complete{};
            ~Attempt() {
                group._sampling = false;
                if (!complete) group.interrupt();
            }
        } attempt{_group};
        _group._sampling = true;
        _group._lifetime = _lifetime;
        _group._tableId = 0;
        InstanceTable::Preparation work;
        const Registrations entries{keys, kinds, tableId, _specials.get(), _specialCount};
        auto *const positions = _rowToOld.get();
        if (!PreparationCoverage::beginImpl<false>(table, work, owners, entries, positions, _mapCapacity)) return false;
        const auto abort = [&table, &work]() noexcept {
            (void)table.abortPrepare(work);
            return false;
        };
        if (!_lifetime || _group._lifetime != _lifetime || entries.next != _specialCount ||
            work.rowCount() != _count - _specialCount) return abort();
        for (uint32_t row = 0; row < work.rowCount(); ++row) {
            const uint32_t i = positions[row];
            if (i >= _count || kinds[i] != Kind::Static ||
                !table.contains({tableId, keys[i].slot, keys[i].generation})) return abort();
            const auto *owner = owners[i];
            if (!owner || table.nextOwner(work) != owner) return abort();
            InstanceTable::Data data{};
            ++stats.inspected;
            if (!readFields(owner, data) || !_lifetime || _group._lifetime != _lifetime) return abort();
            const auto before = work.bytesWritten();
            // prepareRow already aborts a rejected row.
            if (!table.prepareRow(work, row, owner, data)) return false;
            stats.bytes += work.bytesWritten() - before;
            stats.changed += work.bytesWritten() != before;
        }
        // Publication expires every prepared position. A reader must rebuild
        // the entire map from the published table before using any index.
        const auto ticket = table.publishAndRead(work);
        if (!ticket.tableId) return false;
        _group._tableId = ticket.tableId;
        const bool valid = (!tableId || ticket.tableId == tableId) &&
                           verify(ticket, work.rowCount()) && _lifetime && _group._lifetime == _lifetime;
        if (!table.endRead(ticket) || !valid) return false;
        attempt.complete = true;
        ++stats.batches;
        _group._tableId = tableId;
        _group._lifetime = _lifetime;
        return true;
    }

private:
    friend class SceneInstances;
    friend class CameraHandoff;

    // Call synchronously from verify, with the same protected views. A query
    // needing its own visit must request reuse=false. Stage results locally:
    // only success of the enclosing sample (including endRead) can commit.
    // Dense items first, then sparse items. Merge by position, never by row.
    template<class Owners, class Consume>
    [[nodiscard]] bool visitRead(const InstanceTable &table, const InstanceTable::ReadTicket &ticket,
                                 uint64_t lifetime, const Owners &owners, const std::vector<Key> &keys,
                                 const std::vector<Kind> &kinds, Consume consume) noexcept {
        static_assert(noexcept(consume(std::declval<const Identity &>())));
        static_assert(noexcept(owners.size()) && noexcept(static_cast<const void *>(owners[0])));
        if (!_group._sampling || !lifetime || lifetime != _lifetime || _group._lifetime != lifetime ||
            _group._tableId != ticket.tableId || _specialCount > _count ||
            owners.size() != _count || keys.size() != _count || kinds.size() != _count) return false;
        const uint32_t rows = _count - _specialCount;
        if (rows > _mapCapacity || !table.hasReadRows(ticket, rows)) return false;

        // Reuse the allocation only. No index from preparation survives publication.
        auto *const positions = _rowToOld.get();
        if (rows) std::fill_n(positions, rows, UINT32_MAX);
        const Registrations entries{keys, kinds, ticket.tableId, _specials.get(), _specialCount};
        uint32_t covered = 0;
        for (uint32_t i = 0; i < _count; ++i) {
            const auto entry = entries[i];
            const void *owner = owners[i];
            if (!owner || _group._lifetime != lifetime) return false;
            if (entry.kind == Kind::Static) {
                uint32_t row = UINT32_MAX;
                if (!table.resolveForRead(ticket, entry.handle, owner, row) || row >= rows ||
                    positions[row] != UINT32_MAX) return false;
                positions[row] = i;
                ++covered;
            } else if (!special(entry.kind) || entry.owner != owner ||
                       entry.handle.slot != UINT32_MAX || entry.handle.generation) {
                return false;
            }
        }
        if (covered != rows || entries.next != _specialCount) return false;

        for (uint32_t row = 0; row < rows; ++row) {
            const uint32_t i = positions[row];
            if (i >= _count) return false;
            const auto &key = keys[i];
            const InstanceTable::Handle h{ticket.tableId, key.slot, key.generation};
            uint32_t checked = UINT32_MAX;
            if (kinds[i] != Kind::Static || !table.resolveForRead(ticket, h, owners[i], checked) ||
                checked != row || !consume(Identity{lifetime, 0, h, i, row, Kind::Static}) ||
                _group._lifetime != lifetime) return false;
        }
        for (uint32_t j = 0; j < _specialCount; ++j) {
            const auto &s = _specials[j];
            const uint32_t i = s.position;
            if (i >= _count || !s.serial || kinds[i] != s.kind || owners[i] != s.owner ||
                keys[i].slot != UINT32_MAX || keys[i].generation || !table.hasReadRows(ticket, rows) ||
                !consume(Identity{lifetime, s.serial, {}, i, UINT32_MAX, s.kind}) ||
                _group._lifetime != lifetime) return false;
        }
        return table.hasReadRows(ticket, rows);
    }

    static bool special(Kind kind) noexcept {
        return kind == Kind::EmptyNull || kind == Kind::EmptyZero || kind == Kind::Excluded;
    }

    struct Special {
        const void *owner;
        uint64_t serial;
        uint32_t position;
        Kind kind;
    };

    // Coverage visits positions once in increasing order. Match the sorted
    // sparse records at that point, without searching for an owner by address.
    struct Registrations {
        const std::vector<Key> &keys;
        const std::vector<Kind> &kinds;
        uint64_t tableId;
        const Special *items;
        uint32_t count;
        mutable uint32_t next{};

        std::size_t size() const noexcept { return keys.size(); }
        PreparationCoverage::Registration operator[](std::size_t i) const noexcept {
            const Kind kind = kinds[i];
            const auto &key = keys[i];
            if (kind == Kind::Static) return {nullptr, kind, {tableId, key.slot, key.generation}};
            if (!special(kind) || next >= count) return {};
            const auto &entry = items[next++];
            if (entry.position != i || entry.kind != kind || !entry.serial) return {};
            return {entry.owner, kind, {0, key.slot, key.generation}};
        }
    };

    // Grow only at registration. Scratch has no live contents to copy.
    template<class T>
    bool grow(std::unique_ptr<T[]> &buffer, uint32_t &capacity, uint32_t used, uint32_t keep) noexcept {
        if (used < capacity) return true;
        const uint64_t limit = std::min<uint64_t>(UINT32_MAX, PTRDIFF_MAX / sizeof(T));
        if (used >= limit) return false;
        const auto n = static_cast<uint32_t>(std::min<uint64_t>(limit, uint64_t(used) + used / 2 + 1));
        std::unique_ptr<T[]> next(new (std::nothrow) T[n]);
        if (!next) return false;
        const uint64_t overlap = uint64_t(_mapCapacity) * sizeof(uint32_t) +
                                 uint64_t(_specialCapacity) * sizeof(Special) + uint64_t(n) * sizeof(T);
        _peakCapacity = std::max<uint64_t>(_peakCapacity, overlap);
        if (keep) {
            std::copy_n(buffer.get(), keep, next.get());
            _specialMoved += uint64_t(keep) * sizeof(T);
        }
        buffer.swap(next);
        capacity = n;
        return true;
    }

    Group &_group;
    uint64_t _lifetime;
    uint64_t _lastSerial{};
    std::unique_ptr<uint32_t[]> _rowToOld;
    std::unique_ptr<Special[]> _specials;
    uint32_t _count{}, _specialCount{}, _mapCapacity{}, _specialCapacity{};
    uint64_t _peakCapacity{}, _specialMoved{}, _specialWritten{};
};

} // namespace cc::scene

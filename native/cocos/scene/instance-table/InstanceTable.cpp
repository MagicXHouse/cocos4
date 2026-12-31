#include "InstanceTable.h"

#include <algorithm>
#include <cmath>
#include <cstddef>

#ifdef CC_INSTANCE_TABLE_TESTS
    #include "InstanceTableTestHooks.h"
#endif

namespace cc::scene {
namespace {

uint64_t issueTableId() noexcept {
    static uint64_t lastId = 0;
#ifdef CC_INSTANCE_TABLE_TESTS
    lastId = std::max(lastId, instanceTableTest::lastIdFloor);
#endif
    return lastId == UINT64_MAX ? 0 : ++lastId;
}

template <class T>
uint64_t maxCount(const std::vector<T> &column) noexcept {
    return std::min<uint64_t>({UINT32_MAX, SIZE_MAX / sizeof(T), column.max_size()});
}

template <class... Columns>
void releaseStorage(Columns &...columns) noexcept {
    (Columns{}.swap(columns), ...);
}

} // namespace

InstanceTable::InstanceTable() noexcept : _tableId(issueTableId()) {
#ifdef CC_INSTANCE_TABLE_TESTS
    _structureVersion = instanceTableTest::initialVersion;
    _batch = instanceTableTest::initialBatch;
#endif
}

bool InstanceTable::ensureVersionAvailable() noexcept {
    // Zero is irreversible. Retain storage until close or destruction.
    if (_structureVersion == UINT64_MAX) {
        _tableId = 0;
    }
    return isUsable();
}

InstanceTable::Handle InstanceTable::insert(const void *owner) {
    if (isBusy() || !isUsable()) {
        return {};
    }
    const bool reuse = _freeHead != INVALID;
    auto rowLimit = std::min({maxCount(_rowToSlot), maxCount(_owners), maxCount(_bounds),
                              maxCount(_layers), maxCount(_visFlags), maxCount(_states)});
    auto slotLimit = maxCount(_slots);
#ifdef CC_INSTANCE_TABLE_TESTS
    rowLimit = std::min(rowLimit, instanceTableTest::maxRows);
    slotLimit = std::min(slotLimit, instanceTableTest::maxSlots);
#endif
    if (_rowToSlot.size() >= rowLimit || (!reuse && _slots.size() >= slotLimit)) {
        return {};
    }
    if (!ensureVersionAvailable()) {
        return {};
    }

    // One version per operation. Publish it on the first relocation, even if
    // a later reserve fails. No logical changes until every column is ready.
    const uint64_t nextVersion = _structureVersion + 1;
    const auto reserveNext = [this, nextVersion](auto &column, uint64_t limit) {
        if (column.size() < column.capacity()) {
            return true;
        }
#ifdef CC_INSTANCE_TABLE_TESTS
        if (instanceTableTest::reservesBeforeFailure == 0) {
            return false;
        }
        if (instanceTableTest::reservesBeforeFailure > 0) {
            --instanceTableTest::reservesBeforeFailure;
        }
#endif
        const uint64_t size = column.size();
        const uint64_t capacity = std::min(limit, size == 0 ? 1 : size * 2);
        column.reserve(static_cast<std::size_t>(capacity));
        _structureVersion = nextVersion;
        return true;
    };
    if (!reserveNext(_rowToSlot, rowLimit) || !reserveNext(_owners, rowLimit) ||
        !reserveNext(_bounds, rowLimit) || !reserveNext(_layers, rowLimit) ||
        !reserveNext(_visFlags, rowLimit) || !reserveNext(_states, rowLimit) ||
        (!reuse && !reserveNext(_slots, slotLimit))) {
        return {};
    }
    _structureVersion = nextVersion;
    const auto row = static_cast<uint32_t>(_rowToSlot.size());
    const auto index = reuse ? _freeHead : static_cast<uint32_t>(_slots.size());
    if (reuse) {
        _freeHead = _slots[index].nextFree;
    } else {
        _slots.emplace_back();
    }
    Slot &slot = _slots[index];
    slot.row = row;
    slot.nextFree = INVALID;
    _rowToSlot.push_back(index);
    _owners.push_back(owner);
    _bounds.push_back({});
    _layers.push_back(0);
    _visFlags.push_back(0);
    _states.push_back(0);
    return {_tableId, index, slot.generation};
}

uint32_t InstanceTable::resolve(Handle handle) const noexcept {
    if (!isUsable() || handle.tableId != _tableId || handle.slot >= _slots.size()) {
        return INVALID;
    }
    const Slot &slot = _slots[handle.slot];
    if (handle.generation == 0 || handle.generation != slot.generation ||
        slot.row >= _rowToSlot.size() || _rowToSlot[slot.row] != handle.slot) {
        return INVALID;
    }
    return slot.row;
}

bool InstanceTable::contains(Handle handle) const noexcept {
    return resolve(handle) != INVALID;
}

bool InstanceTable::matchesOwner(Handle handle, const void *expectedOwner) const noexcept {
    if (!expectedOwner || isBusy()) return false;
    const uint32_t row = resolve(handle);
    return row != INVALID && row < _owners.size() && _owners[row] == expectedOwner;
}

bool InstanceTable::write(Handle handle, const Data &data) noexcept {
    if (isBusy()) {
        return false;
    }
    const uint32_t row = resolve(handle);
    if (row == INVALID) {
        return false;
    }
    _bounds[row] = data.bounds;
    _layers[row] = data.layer;
    _visFlags[row] = data.visFlags;
    _states[row] = data.state | Initialized;
    return true;
}

void InstanceTable::Slot::release(uint32_t index, uint32_t &freeHead) noexcept {
    row = INVALID;
    uint32_t limit = UINT32_MAX;
#ifdef CC_INSTANCE_TABLE_TESTS
    limit = instanceTableTest::maxGeneration;
#endif
    if (generation >= limit) {
        generation = 0;
        nextFree = INVALID;
        return;
    }
    ++generation;
    nextFree = freeHead;
    freeHead = index;
}

bool InstanceTable::erase(Handle handle) noexcept {
    if (isBusy()) {
        return false;
    }
    const uint32_t row = resolve(handle);
    return row != INVALID && eraseResolved(row);
}

bool InstanceTable::eraseIfOwner(Handle handle, const void *expectedOwner) noexcept {
    if (isBusy()) {
        return false;
    }
    const uint32_t row = resolve(handle);
    if (row == INVALID || _owners[row] != expectedOwner) {
        return false;
    }
    return eraseResolved(row);
}

bool InstanceTable::eraseResolved(uint32_t row) noexcept {
    if (!ensureVersionAvailable()) {
        return false;
    }
    const uint32_t slot = _rowToSlot[row];
    ++_structureVersion;
    if (row != _rowToSlot.size() - 1) {
        _rowToSlot[row] = _rowToSlot.back();
        _owners[row] = _owners.back();
        _bounds[row] = _bounds.back();
        _layers[row] = _layers.back();
        _visFlags[row] = _visFlags.back();
        _states[row] = _states.back();
        _slots[_rowToSlot[row]].row = row;
    }
    _rowToSlot.pop_back();
    _owners.pop_back();
    _bounds.pop_back();
    _layers.pop_back();
    _visFlags.pop_back();
    _states.pop_back();
    _slots[slot].release(slot, _freeHead);
    return true;
}

bool InstanceTable::clear() noexcept {
    if (isBusy() || !ensureVersionAvailable()) {
        return false;
    }
    _tableId = issueTableId();
    if (!isUsable()) {
        return false;
    }
    ++_structureVersion;
    // Only live rows contribute a new free or retired slot.
    for (const uint32_t index : _rowToSlot) {
        _slots[index].release(index, _freeHead);
    }
    _rowToSlot.clear();
    _owners.clear();
    _bounds.clear();
    _layers.clear();
    _visFlags.clear();
    _states.clear();
    return true;
}

bool InstanceTable::close() noexcept {
    if (isBusy()) {
        return false;
    }
    _tableId = 0;
    _freeHead = INVALID;
    releaseStorage(_slots, _rowToSlot, _owners, _bounds, _layers, _visFlags, _states);
    return true;
}

const void *InstanceTable::nextOwner(const Preparation &work) const noexcept {
    return preparing(work) && work._nextRow < work._rowCount ? _owners[work._nextRow] : nullptr;
}

uint64_t InstanceTable::capacityBytes() const noexcept {
    return sizeof(Slot) * _slots.capacity() + sizeof(uint32_t) * _rowToSlot.capacity() +
           sizeof(const void *) * _owners.capacity() + sizeof(Bounds6) * _bounds.capacity() +
           sizeof(uint32_t) * (_layers.capacity() + _visFlags.capacity()) + _states.capacity();
}

bool InstanceTable::beginPrepare(Preparation &work) noexcept {
    if (isBusy() || !isUsable() || work._tableId != 0) {
        return false;
    }
    // Check before any unpublished writes. Only a complete batch consumes it.
    if (_batch == UINT64_MAX) {
        _tableId = 0;
        return false;
    }
    _phase = Phase::Preparing;
    work._tableId = _tableId;
    work._nextRow = 0;
    work._rowCount = static_cast<uint32_t>(_rowToSlot.size());
    work._bytesWritten = 0;
    return true;
}

bool InstanceTable::preparing(const Preparation &work) const noexcept {
    return _phase == Phase::Preparing && work._tableId == _tableId;
}

bool InstanceTable::resolveForPrepare(const Preparation &work, Handle handle, const void *expectedOwner,
                                      uint32_t &outRow) const noexcept {
    if (!preparing(work) || work._nextRow != 0 || !expectedOwner) {
        return false;
    }
    const uint32_t count = work.rowCount();
    if (_rowToSlot.size() != count || _owners.size() != count || _bounds.size() != count ||
        _layers.size() != count || _visFlags.size() != count || _states.size() != count) {
        return false;
    }
    const uint32_t row = resolve(handle);
    if (row == INVALID || _owners[row] != expectedOwner) {
        return false;
    }
    outRow = row;
    return true;
}

bool InstanceTable::prepareRow(Preparation &work, uint32_t row, const void *owner, const Data &data) noexcept {
    if (!preparing(work)) {
        return false;
    }
    const auto &b = data.bounds;
    if (row != work._nextRow || row >= work._rowCount || _owners[row] != owner ||
        !std::isfinite(b.centerX) || !std::isfinite(b.centerY) || !std::isfinite(b.centerZ) ||
        !std::isfinite(b.halfX) || !std::isfinite(b.halfY) || !std::isfinite(b.halfZ)) {
        (void)abortPrepare(work);
        return false;
    }

    const bool first = (_states[row] & Initialized) == 0;
    const auto &old = _bounds[row];
    if (first || old.centerX != b.centerX || old.centerY != b.centerY || old.centerZ != b.centerZ ||
        old.halfX != b.halfX || old.halfY != b.halfY || old.halfZ != b.halfZ) {
        _bounds[row] = b;
        work._bytesWritten += sizeof(Bounds6);
    }
    if (first || _layers[row] != data.layer) {
        _layers[row] = data.layer;
        work._bytesWritten += sizeof(data.layer);
    }
    if (first || _visFlags[row] != data.visFlags) {
        _visFlags[row] = data.visFlags;
        work._bytesWritten += sizeof(data.visFlags);
    }
    const uint8_t state = data.state | Initialized;
    if (_states[row] != state) {
        _states[row] = state;
        work._bytesWritten += sizeof(state);
    }
    ++work._nextRow;
    return true;
}

bool InstanceTable::abortPrepare(Preparation &work) noexcept {
    if (!preparing(work)) {
        return false;
    }
    work._tableId = 0;
    _phase = Phase::Writable;
    return true;
}

InstanceTable::ReadTicket InstanceTable::publishAndRead(Preparation &work) noexcept {
    if (!preparing(work)) {
        return {};
    }
    if (work._nextRow != work._rowCount) {
        (void)abortPrepare(work);
        return {};
    }
    work._tableId = 0;
    ++_batch;
    _phase = Phase::Reading;
    return {_tableId, _structureVersion, _batch};
}

bool InstanceTable::reading(const ReadTicket &ticket) const noexcept {
    return _phase == Phase::Reading && ticket.tableId == _tableId &&
           ticket.structureVersion == _structureVersion && ticket.batch == _batch;
}

bool InstanceTable::hasReadRows(const ReadTicket &ticket, uint32_t count) const noexcept {
    return reading(ticket) && _rowToSlot.size() == count && _owners.size() == count &&
           _bounds.size() == count && _layers.size() == count && _visFlags.size() == count &&
           _states.size() == count;
}

bool InstanceTable::resolveForRead(const ReadTicket &ticket, Handle handle, const void *expectedOwner,
                                   uint32_t &outRow) const noexcept {
    if (!expectedOwner || !hasReadRows(ticket, static_cast<uint32_t>(_owners.size()))) return false;
    const uint32_t row = resolve(handle);
    if (row == INVALID || _owners[row] != expectedOwner || !(_states[row] & Initialized)) return false;
    outRow = row;
    return true;
}

bool InstanceTable::readRows(const ReadTicket &ticket, uint32_t first, uint32_t count, ReadRow *out) const noexcept {
    if (!reading(ticket) || first > _owners.size() || count > _owners.size() - first ||
        (count != 0 && out == nullptr)) {
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t row = first + i;
        out[i] = {_owners[row], {_bounds[row], _layers[row], _visFlags[row], _states[row]}};
    }
    return true;
}

bool InstanceTable::readHandle(const ReadTicket &ticket, Handle handle, ReadRow &out) const noexcept {
    return reading(ticket) && readRows(ticket, resolve(handle), 1, &out);
}

bool InstanceTable::endRead(const ReadTicket &ticket) noexcept {
    if (!reading(ticket)) {
        return false;
    }
    _phase = Phase::Writable;
    return true;
}

} // namespace cc::scene

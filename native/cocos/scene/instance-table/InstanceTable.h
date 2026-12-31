#pragma once

#include <cstdint>
#include <vector>

namespace cc::scene {

// Single-threaded. The caller owns the objects and guarantees unique registrations.
class InstanceTable final {
public:
    struct Handle {
        uint64_t tableId{0};
        uint32_t slot{UINT32_MAX};
        uint32_t generation{0};
    };
    static_assert(sizeof(Handle) == 16);

    struct Bounds6 {
        float centerX, centerY, centerZ;
        float halfX, halfY, halfZ;
    };
    static_assert(sizeof(float) == 4 && sizeof(Bounds6) == 24);

    enum State : uint8_t {
        Enabled = 1U << 0,
        HasNode = 1U << 1,
        HasBounds = 1U << 2,
        CastShadow = 1U << 3,
        Initialized = 1U << 4,
    };

    struct Data {
        Bounds6 bounds{};
        uint32_t layer{0};
        uint32_t visFlags{0};
        uint8_t state{0};
    };

    // Keep this object alive until publishAndRead or abortPrepare. It owns
    // the only cursor for this attempt and never calls back into the table.
    class Preparation final {
    public:
        Preparation() = default;
        Preparation(const Preparation &) = delete;
        Preparation &operator=(const Preparation &) = delete;

        [[nodiscard]] uint32_t rowCount() const noexcept { return _rowCount; }
        [[nodiscard]] uint64_t bytesWritten() const noexcept { return _bytesWritten; }

    private:
        friend class InstanceTable;
        uint64_t _tableId{0};
        uint64_t _bytesWritten{0};
        uint32_t _rowCount{0};
        uint32_t _nextRow{0};
    };

    struct ReadTicket {
        uint64_t tableId{0};
        uint64_t structureVersion{0};
        uint64_t batch{0};
    };

    struct ReadRow {
        const void *owner{nullptr};
        Data data{};
    };

    InstanceTable() noexcept;
    InstanceTable(const InstanceTable &) = delete;
    InstanceTable &operator=(const InstanceTable &) = delete;
    InstanceTable(InstanceTable &&) = delete;
    InstanceTable &operator=(InstanceTable &&) = delete;

    // A zero tableId reports failure. A successful insertion starts uninitialized.
    [[nodiscard]] Handle insert(const void *owner);
    [[nodiscard]] bool contains(Handle handle) const noexcept;
    // Outside prepare/read only. Compare the registered address by value.
    // The caller protects the object's lifetime; this grants no borrow.
    [[nodiscard]] bool matchesOwner(Handle handle, const void *expectedOwner) const noexcept;
    // A complete point write sets Initialized. Identity and owner stay fixed.
    [[nodiscard]] bool write(Handle handle, const Data &data) noexcept;
    [[nodiscard]] bool erase(Handle handle) noexcept;
    // Compare the borrowed pointer by value. A mismatch never consumes a version.
    [[nodiscard]] bool eraseIfOwner(Handle handle, const void *expectedOwner) noexcept;
    // Clear preserves storage and slot history. Close permanently releases both.
    [[nodiscard]] bool clear() noexcept;
    [[nodiscard]] bool close() noexcept;
    // False after close or counter exhaustion. Capacity rejection is recoverable.
    [[nodiscard]] bool isUsable() const noexcept { return _tableId != 0; }
    [[nodiscard]] bool isBusy() const noexcept { return _phase != Phase::Writable; }

    // Submit dense rows exactly once in order. An invalid row or early finish
    // aborts this attempt. An unavailable source must explicitly abort.
    // Only the next owner of a live preparation may be sampled.
    [[nodiscard]] const void *nextOwner(const Preparation &work) const noexcept;
    [[nodiscard]] uint64_t capacityBytes() const noexcept;
    [[nodiscard]] bool beginPrepare(Preparation &work) noexcept;
    // Check registrations in any order against independently supplied owners.
    // The first successful prepareRow disables lookup for the rest of this
    // batch, even if it writes no bytes. This check never advances the cursor.
    // The returned row expires on abort or publication.
    // Failure leaves outRow unchanged.
    [[nodiscard]] bool resolveForPrepare(const Preparation &work, Handle handle, const void *expectedOwner,
                                         uint32_t &outRow) const noexcept;
    [[nodiscard]] bool prepareRow(Preparation &work, uint32_t row, const void *owner, const Data &data) noexcept;
    [[nodiscard]] bool abortPrepare(Preparation &work) noexcept;
    [[nodiscard]] ReadTicket publishAndRead(Preparation &work) noexcept;

    // Copy a checked range into caller storage. End the borrow before any
    // external call or destruction. Row indices and owner borrows expire then.
    // Resolve the independently registered full handle and owner again in
    // this read. A returned dense row expires at endRead. Failure preserves it.
    [[nodiscard]] bool hasReadRows(const ReadTicket &ticket, uint32_t count) const noexcept;
    [[nodiscard]] bool resolveForRead(const ReadTicket &ticket, Handle handle, const void *expectedOwner,
                                      uint32_t &outRow) const noexcept;
    [[nodiscard]] bool readRows(const ReadTicket &ticket, uint32_t first, uint32_t count, ReadRow *out) const noexcept;
    [[nodiscard]] bool readHandle(const ReadTicket &ticket, Handle handle, ReadRow &out) const noexcept;
    [[nodiscard]] bool endRead(const ReadTicket &ticket) noexcept;

private:
    friend struct InstanceTableTest;
    enum class Phase : uint8_t {
        Writable,
        Preparing,
        Reading,
    };
    static constexpr uint32_t INVALID = UINT32_MAX;

    struct Slot {
        uint32_t row{INVALID};
        uint32_t generation{1};
        uint32_t nextFree{INVALID};

        void release(uint32_t index, uint32_t &freeHead) noexcept;
    };
    static_assert(sizeof(Slot) == 12);

    uint32_t resolve(Handle handle) const noexcept;
    bool eraseResolved(uint32_t row) noexcept;
    bool ensureVersionAvailable() noexcept;
    bool preparing(const Preparation &work) const noexcept;
    bool reading(const ReadTicket &ticket) const noexcept;

    uint64_t _tableId;
    uint64_t _structureVersion{1};
    uint64_t _batch{0};
    uint32_t _freeHead{INVALID};
    Phase _phase{Phase::Writable};
    std::vector<Slot> _slots;

    std::vector<uint32_t> _rowToSlot;
    std::vector<const void *> _owners;
    std::vector<Bounds6> _bounds;
    std::vector<uint32_t> _layers;
    std::vector<uint32_t> _visFlags;
    std::vector<uint8_t> _states;
};

} // namespace cc::scene

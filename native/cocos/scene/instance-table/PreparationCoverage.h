#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <type_traits>

#include "InstanceTable.h"

namespace cc::scene {

// Single-threaded. Protect the current list, its unique live owners and the
// matching registrations for the entire preparation. View access must not
// invoke callbacks, reenter the table or read Model fields.
struct PreparationCoverage final {
    enum class Kind : uint8_t { Unknown, Static, EmptyNull, EmptyZero, Excluded, Revoked };

    struct Registration {
        const void *owner{nullptr};
        Kind kind{Kind::Unknown};
        InstanceTable::Handle handle{};
    };

    // oldOwners[i] is the authoritative owner in the current scene order, never
    // derived from registrations[i] or the table. registrations[i] must preserve
    // the original kind and full identity, including malformed non-static keys.
    // Both views provide nonthrowing, constant-time size() and indexing without
    // allocation. They can project existing columns without copying the list.
    //
    // rowToOld is disjoint caller scratch, capacity in uint32_t elements. Only
    // success yields [0, work.rowCount()) and transfers the live preparation to
    // the caller for ordered prepareRow calls. Discard the map on abort or
    // publication. Rebuild even when only special items changed.
    // Failure leaves pre-existing preparations alone. If scratch was touched,
    // the whole attempted range is reset to UINT32_MAX before returning false.
    template <class OldOwners, class Registrations>
    [[nodiscard]] static bool begin(InstanceTable &table, InstanceTable::Preparation &work,
                                    const OldOwners &oldOwners, const Registrations &registrations,
                                    uint32_t *rowToOld, std::size_t capacity) noexcept {
        return beginImpl<true>(table, work, oldOwners, registrations, rowToOld, capacity);
    }

private:
    friend class ScenePreparation;
    // The public adapter requires an independent owner in every registration.
    // In the native scene, static owners exist only in the table. Require a
    // null projection for them and rely on the same mandatory full resolve.
    template <bool SuppliedStaticOwner, class OldOwners, class Registrations>
    static bool beginImpl(InstanceTable &table, InstanceTable::Preparation &work,
                          const OldOwners &oldOwners, const Registrations &registrations,
                          uint32_t *rowToOld, std::size_t capacity) noexcept {
        static_assert(std::is_same_v<decltype(oldOwners.size()), std::size_t> &&
                      std::is_same_v<decltype(registrations.size()), std::size_t>);
        static_assert(noexcept(oldOwners.size()) && noexcept(registrations.size()) &&
                      noexcept(static_cast<const void *>(oldOwners[0])) && noexcept(Registration(registrations[0])));

        const std::size_t count = oldOwners.size();
        if (registrations.size() != count || count > UINT32_MAX ||
            capacity > SIZE_MAX / sizeof(uint32_t) || (capacity != 0 && !rowToOld)) {
            return false;
        }

        // Even an empty or all-special list must acquire a real zero-row batch.
        if (!table.beginPrepare(work)) {
            return false;
        }
        const uint32_t rows = work.rowCount();
        if (rows > count || rows > capacity) {
            (void)table.abortPrepare(work);
            return false;
        }

        if (rows != 0) {
            std::fill_n(rowToOld, rows, UINT32_MAX);
        }
        if (!cover<SuppliedStaticOwner>(table, work, oldOwners, registrations, count, rowToOld)) {
            if (rows != 0) {
                std::fill_n(rowToOld, rows, UINT32_MAX);
            }
            (void)table.abortPrepare(work);
            return false;
        }
        return true;
    }

    template <bool SuppliedStaticOwner, class OldOwners, class Registrations>
    static bool cover(const InstanceTable &table, const InstanceTable::Preparation &work,
                      const OldOwners &oldOwners, const Registrations &registrations,
                      std::size_t count, uint32_t *rowToOld) noexcept {
        uint32_t covered = 0;
        for (std::size_t i = 0; i < count; ++i) {
            const void *expectedOwner = oldOwners[i];
            const Registration entry = registrations[i];
            const bool tableOnly = !SuppliedStaticOwner && entry.kind == Kind::Static;
            if (!expectedOwner || entry.owner != (tableOnly ? nullptr : expectedOwner)) {
                return false;
            }
            const auto &handle = entry.handle;
            switch (entry.kind) {
                case Kind::Static: {
                    uint32_t row = UINT32_MAX;
                    if (!table.resolveForPrepare(work, handle, expectedOwner, row) ||
                        row >= work.rowCount() || rowToOld[row] != UINT32_MAX) {
                        return false;
                    }
                    rowToOld[row] = static_cast<uint32_t>(i);
                    ++covered;
                    break;
                }
                case Kind::EmptyNull:
                case Kind::EmptyZero:
                case Kind::Excluded:
                    if (handle.tableId != 0 || handle.slot != UINT32_MAX || handle.generation != 0) {
                        return false;
                    }
                    break;
                default:
                    return false;
            }
        }
        // Every counted row is distinct and in range, so equality rules out gaps.
        return covered == work.rowCount();
    }
};

} // namespace cc::scene

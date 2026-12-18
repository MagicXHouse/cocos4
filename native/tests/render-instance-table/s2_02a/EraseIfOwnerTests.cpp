#include "TestCheck.h"
#include "scene/instance-table/InstanceTable.h"

#include <array>
#include <cstddef>
#include <initializer_list>
#include <string_view>
#include <utility>
#include <vector>

#ifdef CC_INSTANCE_TABLE_TESTS
    #include "InstanceTableTestHooks.h"
#endif

namespace cc::scene {
namespace {

using Table = InstanceTable;
using Handle = Table::Handle;

constexpr char OWNERS[] = "ABCDEFGHIJKLM";

const void *owner(char name) {
    return &OWNERS[name - 'A'];
}

Table::Data sample(char name) {
    const auto id = static_cast<uint32_t>(name - 'A' + 1);
    const auto x = static_cast<float>(id * 10);
    return {{x + 1, x + 2, x + 3, x + 4, x + 5, x + 6}, 100 + id, 200 + id, static_cast<uint8_t>(id)};
}

void checkBounds(const Table::Bounds6 &actual, const Table::Bounds6 &expected) {
    CHECK(actual.centerX == expected.centerX);
    CHECK(actual.centerY == expected.centerY);
    CHECK(actual.centerZ == expected.centerZ);
    CHECK(actual.halfX == expected.halfX);
    CHECK(actual.halfY == expected.halfY);
    CHECK(actual.halfZ == expected.halfZ);
}

Handle add(Table &table, char name) {
    const auto handle = table.insert(owner(name));
    CHECK(table.contains(handle));
    CHECK(table.write(handle, sample(name)));
    return handle;
}

struct ExpectedRow {
    Handle handle;
    char name;
    bool filled{true};
};

} // namespace

// Read-only witness for this executable. Never borrow a row across a table operation.
struct InstanceTableTest {
    using Storage = std::array<std::pair<uintptr_t, std::size_t>, 7>;

    static Storage storage(const Table &table) {
        const auto location = [](const auto &column) {
            return std::make_pair(reinterpret_cast<uintptr_t>(column.data()), column.capacity());
        };
        return {location(table._slots), location(table._rowToSlot), location(table._owners),
                location(table._bounds), location(table._layers), location(table._visFlags), location(table._states)};
    }

    explicit InstanceTableTest(const Table &table)
    : id(table._tableId),
      version(table._structureVersion),
      batch(table._batch),
      phase(table._phase),
      head(table._freeHead),
      allocations(storage(table)),
      slots(table._slots),
      rowToSlot(table._rowToSlot),
      owners(table._owners),
      bounds(table._bounds),
      layers(table._layers),
      visFlags(table._visFlags),
      states(table._states) {}

    void checkUnchanged(const Table &table) const {
        CHECK(table._tableId == id);
        checkRetainedStorage(table);
    }

    // Exhaustion invalidates the table id but must leave all other state intact.
    void checkRetainedStorage(const Table &table) const {
        CHECK(table._structureVersion == version);
        CHECK(table._batch == batch);
        CHECK(table._phase == phase);
        CHECK(table._freeHead == head);
        CHECK(storage(table) == allocations);
        CHECK(table._slots.size() == slots.size());
        for (std::size_t i = 0; i < slots.size(); ++i) {
            CHECK(table._slots[i].row == slots[i].row);
            CHECK(table._slots[i].generation == slots[i].generation);
            CHECK(table._slots[i].nextFree == slots[i].nextFree);
        }
        CHECK(table._rowToSlot == rowToSlot);
        CHECK(table._owners == owners);
        CHECK(table._bounds.size() == bounds.size());
        for (std::size_t i = 0; i < bounds.size(); ++i) {
            checkBounds(table._bounds[i], bounds[i]);
        }
        CHECK(table._layers == layers);
        CHECK(table._visFlags == visFlags);
        CHECK(table._states == states);
    }

    static void checkRows(const Table &table, std::initializer_list<ExpectedRow> rows) {
        CHECK(table.isUsable());
        CHECK(table._rowToSlot.size() == rows.size());
        CHECK(table._owners.size() == rows.size());
        CHECK(table._bounds.size() == rows.size());
        CHECK(table._layers.size() == rows.size());
        CHECK(table._visFlags.size() == rows.size());
        CHECK(table._states.size() == rows.size());
        std::size_t i = 0;
        for (const auto &row : rows) {
            const auto h = row.handle;
            CHECK(table.contains(h));
            CHECK(table._rowToSlot[i] == h.slot);
            CHECK(h.slot < table._slots.size());
            const auto &slot = table._slots[h.slot];
            CHECK(slot.row == i);
            CHECK(slot.generation == h.generation);
            CHECK(slot.nextFree == Table::INVALID);
            CHECK(table._owners[i] == owner(row.name));
            const auto data = row.filled ? sample(row.name) : Table::Data{};
            checkBounds(table._bounds[i], data.bounds);
            CHECK(table._layers[i] == data.layer);
            CHECK(table._visFlags[i] == data.visFlags);
            CHECK(table._states[i] == (row.filled ? data.state | Table::Initialized : 0));
            ++i;
        }
    }

    static void checkReleasedSlot(const Table &table, uint32_t index, uint32_t generation, uint32_t freeHead) {
        CHECK(index < table._slots.size());
        const auto &slot = table._slots[index];
        CHECK(slot.row == Table::INVALID);
        CHECK(slot.generation == generation);
        CHECK(slot.nextFree == Table::INVALID);
        CHECK(table._freeHead == freeHead);
    }

    static uint64_t structureVersion(const Table &table) { return table._structureVersion; }

    uint64_t id;
    uint64_t version;
    uint64_t batch;
    Table::Phase phase;
    uint32_t head;
    Storage allocations;
    std::vector<Table::Slot> slots;
    std::vector<uint32_t> rowToSlot;
    std::vector<const void *> owners;
    std::vector<Table::Bounds6> bounds;
    std::vector<uint32_t> layers;
    std::vector<uint32_t> visFlags;
    std::vector<uint8_t> states;
};

namespace {

using Witness = InstanceTableTest;

void reject(Table &table, Handle h, const void *expectedOwner, std::string_view reason) {
    const Witness before(table);
    std::cout << "  reject " << reason << " h=" << h.tableId << '/' << h.slot << '/' << h.generation
              << " version=" << before.version << " batch=" << before.batch << '\n';
    CHECK(!table.eraseIfOwner(h, expectedOwner));
    before.checkUnchanged(table);
}

void removeOnce(Table &table, Handle h, char name) {
    const auto version = Witness::structureVersion(table);
    CHECK(table.eraseIfOwner(h, owner(name)));
    CHECK(Witness::structureVersion(table) == version + 1);
    CHECK(!table.contains(h));
}

void mixedRows() {
    std::cout << "G1 A03: X excluded, ABCD -> ADC -> ADCE\n";
    Table table;
    const auto a = add(table, 'A');
    const auto b = add(table, 'B');
    const auto c = add(table, 'C');
    const auto d = add(table, 'D');
    CHECK(a.slot == 0 && b.slot == 1 && c.slot == 2 && d.slot == 3);
    CHECK(a.generation == 1 && b.generation == 1 && c.generation == 1 && d.generation == 1);
    Witness::checkRows(table, {{a, 'A'}, {b, 'B'}, {c, 'C'}, {d, 'D'}});
    removeOnce(table, b, 'B');
    Witness::checkRows(table, {{a, 'A'}, {d, 'D'}, {c, 'C'}});
    Witness::checkReleasedSlot(table, b.slot, 2, b.slot);
    const auto e = table.insert(owner('E'));
    CHECK(e.slot == b.slot && e.generation == 2 && e.tableId == b.tableId);
    Witness::checkRows(table, {{a, 'A'}, {d, 'D'}, {c, 'C'}, {e, 'E', false}});
    std::cout << "PASS G1 slots=[0,3,2,1] generation=[1,1,1,2] E uninitialized\n";

    std::cout << "G2 A03.4/D04: reject stale and mismatched owners, then erase C\n";
    reject(table, b, owner('B'), "stale B");
    reject(table, b, owner('E'), "stale B with current E owner");
    reject(table, c, owner('D'), "C with D owner");
    reject(table, c, nullptr, "C with null owner");
    Witness::checkRows(table, {{a, 'A'}, {d, 'D'}, {c, 'C'}, {e, 'E', false}});
    removeOnce(table, c, 'C');
    Witness::checkRows(table, {{a, 'A'}, {d, 'D'}, {e, 'E', false}});
    reject(table, c, owner('C'), "repeated C");
    removeOnce(table, e, 'E');
    Witness::checkRows(table, {{a, 'A'}, {d, 'D'}});
    removeOnce(table, d, 'D');
    Witness::checkRows(table, {{a, 'A'}});

    // insert accepts a null owner. Null must still match exactly.
    Table nullTable;
    const auto nullHandle = nullTable.insert(nullptr);
    CHECK(nullTable.contains(nullHandle));
    reject(nullTable, nullHandle, owner('A'), "null registration with non-null owner");
    CHECK(nullTable.eraseIfOwner(nullHandle, nullptr));
    Witness::checkRows(nullTable, {});
    std::cout << "PASS G2 wrong owner, exact null, repeat, uninitialized and initialized tail\n";
}

void staleAndForeign() {
    std::cout << "G3 same pointer, stale generation, wrong table, clear and close\n";
    Table table;
    Table other;
    const auto old = add(table, 'M');
    removeOnce(table, old, 'M');
    const auto current = add(table, 'M');
    CHECK(current.slot == old.slot && current.generation == old.generation + 1);
    reject(table, old, owner('M'), "same M, old handle");
    reject(table, {}, owner('M'), "default handle");
    reject(table, {current.tableId, current.slot, 0}, owner('M'), "generation zero");
    reject(table, {current.tableId, current.slot, current.generation + 1}, owner('M'), "future generation");
    reject(table, {current.tableId, 1, current.generation}, owner('M'), "past last slot");
    reject(table, {current.tableId, UINT32_MAX, current.generation}, owner('M'), "invalid slot");

    const auto first = add(other, 'A');
    removeOnce(other, first, 'A');
    const auto foreign = add(other, 'D');
    CHECK(foreign.tableId != current.tableId);
    CHECK(foreign.slot == current.slot && foreign.generation == current.generation);
    const Witness otherBefore(other);
    reject(table, foreign, owner('M'), "foreign table with same slot and generation");
    Witness::checkRows(table, {{current, 'M'}});
    CHECK(table.clear());
    const auto afterClear = add(table, 'M');
    CHECK(afterClear.tableId != current.tableId);
    reject(table, current, owner('M'), "pre-clear handle");
    Witness::checkRows(table, {{afterClear, 'M'}});
    CHECK(table.close());
    reject(table, afterClear, owner('M'), "closed table");
    otherBefore.checkUnchanged(other);
    std::cout << "PASS G3 other table unchanged\n";
}

void busyPhases() {
    std::cout << "G4 A10: preparation and read borrow\n";
    Table table;
    const auto c = table.insert(owner('C'));
    const auto d = table.insert(owner('D'));
    Table::Preparation work;
    CHECK(table.beginPrepare(work));
    CHECK(table.prepareRow(work, 0, owner('C'), sample('C')));
    const auto written = work.bytesWritten();
    CHECK(written > 0 && work.rowCount() == 2);
    reject(table, c, owner('C'), "preparing, matching owner");
    reject(table, c, owner('D'), "preparing, wrong owner");
    CHECK(work.rowCount() == 2 && work.bytesWritten() == written);
    CHECK(table.prepareRow(work, 1, owner('D'), sample('D')));
    const auto ticket = table.publishAndRead(work);
    CHECK(ticket.tableId == c.tableId && ticket.batch == 1);
    reject(table, c, owner('C'), "reading, matching owner");
    reject(table, c, owner('D'), "reading, wrong owner");
    Table::ReadRow rows[2]{};
    CHECK(table.readRows(ticket, 0, 2, rows));
    for (std::size_t i = 0; i < 2; ++i) {
        const char name = i == 0 ? 'C' : 'D';
        const auto data = sample(name);
        CHECK(rows[i].owner == owner(name));
        checkBounds(rows[i].data.bounds, data.bounds);
        CHECK(rows[i].data.layer == data.layer);
        CHECK(rows[i].data.visFlags == data.visFlags);
        CHECK(rows[i].data.state == (data.state | Table::Initialized));
    }
    CHECK(table.endRead(ticket));
    removeOnce(table, c, 'C');
    Witness::checkRows(table, {{d, 'D'}});
    std::cout << "PASS G4 original preparation continued, original ticket read and ended\n";
}

#ifdef CC_INSTANCE_TABLE_TESTS
void versionLimit() {
    std::cout << "G5 R5: owner must be checked before version exhaustion\n";
    const auto savedVersion = instanceTableTest::initialVersion;
    instanceTableTest::initialVersion = UINT64_MAX - 4;
    Table table;
    instanceTableTest::initialVersion = savedVersion;

    const auto c = add(table, 'C');
    const auto d = add(table, 'D');
    const auto e = add(table, 'E');
    CHECK(Witness::structureVersion(table) == UINT64_MAX - 1);
    removeOnce(table, e, 'E');
    CHECK(Witness::structureVersion(table) == UINT64_MAX);
    Witness::checkRows(table, {{c, 'C'}, {d, 'D'}});
    Witness::checkReleasedSlot(table, e.slot, 2, e.slot);

    reject(table, e, owner('E'), "stale E at MAX");
    reject(table, c, owner('D'), "C with D owner at MAX");
    Witness::checkRows(table, {{c, 'C'}, {d, 'D'}});
    const Witness atLimit(table);
    CHECK(!table.eraseIfOwner(c, owner('C')));
    CHECK(!table.isUsable());
    CHECK(!table.contains(c) && !table.contains(d));
    atLimit.checkRetainedStorage(table);
    reject(table, d, owner('D'), "terminal table");
    CHECK(table.close());
    for (const auto &allocation : Witness::storage(table)) {
        CHECK(allocation.second == 0);
    }
    CHECK(table.close());
    std::cout << "PASS G5 MAX-1 -> MAX, stale/wrong owner unchanged, match exhausted without deletion, closed\n";
}

void retirement() {
    std::cout << "G6a generation limit: retire only the exhausted slot\n";
    const auto savedGeneration = instanceTableTest::maxGeneration;
    instanceTableTest::maxGeneration = 2;
    Table table;
    const auto a = add(table, 'A');
    const auto b = add(table, 'B');
    const auto c = add(table, 'C');
    removeOnce(table, b, 'B');
    const auto d = add(table, 'D');
    CHECK(d.slot == b.slot && d.generation == 2);
    removeOnce(table, c, 'C');
    Witness::checkReleasedSlot(table, c.slot, 2, c.slot);
    removeOnce(table, d, 'D');
    Witness::checkReleasedSlot(table, d.slot, 0, c.slot);
    Witness::checkReleasedSlot(table, c.slot, 2, c.slot);
    Witness::checkRows(table, {{a, 'A'}});
    reject(table, d, owner('D'), "retired slot");
    const auto e = add(table, 'E');
    CHECK(e.slot == c.slot && e.generation == 2);
    const auto f = add(table, 'F');
    CHECK(f.slot == 3 && f.generation == 1);
    Witness::checkReleasedSlot(table, d.slot, 0, UINT32_MAX);
    Witness::checkRows(table, {{a, 'A'}, {e, 'E'}, {f, 'F'}});
    instanceTableTest::maxGeneration = savedGeneration;
    std::cout << "PASS G6a retired slot generation=0, free slot reused before fresh slot\n";
}
#endif

void legacyErase() {
    std::cout << "G6b legacy erase: middle, reuse, tail\n";
    Table table;
    const auto a = add(table, 'A');
    const auto b = add(table, 'B');
    const auto c = add(table, 'C');
    const auto version = Witness::structureVersion(table);
    CHECK(table.erase(b));
    CHECK(Witness::structureVersion(table) == version + 1);
    Witness::checkRows(table, {{a, 'A'}, {c, 'C'}});
    const auto d = add(table, 'D');
    CHECK(d.slot == b.slot && d.generation == b.generation + 1);
    Witness::checkRows(table, {{a, 'A'}, {c, 'C'}, {d, 'D'}});
    const Witness before(table);
    CHECK(!table.erase(b));
    before.checkUnchanged(table);
    CHECK(table.erase(d));
    CHECK(Witness::structureVersion(table) == before.version + 1);
    CHECK(!table.contains(d));
    Witness::checkRows(table, {{a, 'A'}, {c, 'C'}});
    Witness::checkReleasedSlot(table, d.slot, 3, d.slot);
    std::cout << "PASS G6b legacy erase preserved\n";
}

} // namespace
} // namespace cc::scene

int main() {
    using namespace cc::scene;
    mixedRows();
    staleAndForeign();
    busyPhases();
#ifdef CC_INSTANCE_TABLE_TESTS
    versionLimit();
    retirement();
#endif
    legacyErase();
    return 0;
}

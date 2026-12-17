#include "TestCheck.h"
#include "scene/instance-table/InstanceTable.h"

#include <array>
#include <initializer_list>
#include <string_view>
#include <type_traits>

#ifdef CC_INSTANCE_TABLE_TESTS
    #include "InstanceTableTestHooks.h"
#endif

namespace cc::scene {
InstanceTable makeTableInOtherFile();
void runBatchTests();

namespace {

using Table = InstanceTable;
using Handle = Table::Handle;
static_assert(std::is_trivially_copyable_v<Handle>);
static_assert(!std::is_copy_constructible_v<Table> && !std::is_copy_assignable_v<Table>);
static_assert(!std::is_move_constructible_v<Table> && !std::is_move_assignable_v<Table>);

constexpr char OWNERS[] = "ABCDEF";

const char *owner(char name) {
    return &OWNERS[name - 'A'];
}

Table::Data sample(char name) {
    constexpr uint8_t STATES[]{
        Table::Enabled,
        Table::HasNode,
        Table::HasBounds,
        Table::Enabled | Table::HasBounds | Table::CastShadow,
        Table::HasNode | Table::CastShadow,
        Table::Enabled | Table::HasNode,
    };
    const auto n = static_cast<uint32_t>(name - 'A' + 1);
    const float x = static_cast<float>(n * 10);
    return {{x + 1, x + 2, x + 3, x + 4, x + 5, x + 6}, 100 + n, 200 + n, STATES[n - 1]};
}

void reject(Table &table, Handle handle, const char *reason) {
    const Table::Data poison{{-1, -2, -3, 4, 5, 6}, UINT32_MAX, UINT32_MAX, 0};
    CHECK(!table.contains(handle));
    CHECK(!table.write(handle, poison));
    CHECK(!table.erase(handle));
    std::cout << "  " << reason << " h=(" << handle.tableId << ',' << handle.slot << ','
              << handle.generation << ") lookup/write/erase=rejected\n";
}

} // namespace

// Only the test executable inspects dense rows. No references to storage escape.
struct InstanceTableTest {
    static uint64_t id(const Table &table) { return table._tableId; }
    static uint64_t version(const Table &table) { return table._structureVersion; }
    static uint64_t batch(const Table &table) { return table._batch; }

    static void checkPartition(const Table &table, size_t active, size_t freeCount, size_t retired) {
        CHECK(table._slots.size() == active + freeCount + retired);
        CHECK(table._rowToSlot.size() == active && table._owners.size() == active);
        CHECK(table._bounds.size() == active && table._layers.size() == active);
        CHECK(table._visFlags.size() == active && table._states.size() == active);
        std::vector<bool> seen(table._slots.size());
        for (size_t row = 0; row < active; ++row) {
            const auto index = table._rowToSlot[row];
            CHECK(index < seen.size() && !seen[index]);
            seen[index] = true;
            const auto &slot = table._slots[index];
            CHECK(slot.row == row && slot.nextFree == Table::INVALID);
            CHECK(slot.generation != 0);
        }
        auto current = table._freeHead;
        for (size_t i = 0; i < freeCount; ++i) {
            CHECK(current < seen.size() && !seen[current]);
            seen[current] = true;
            const auto &slot = table._slots[current];
            CHECK(slot.row == Table::INVALID && slot.generation != 0);
            current = slot.nextFree;
        }
        CHECK(current == Table::INVALID);
        size_t retiredCount = 0;
        for (size_t i = 0; i < seen.size(); ++i) {
            if (!seen[i]) {
                const auto &slot = table._slots[i];
                CHECK(slot.row == Table::INVALID && slot.generation == 0 && slot.nextFree == Table::INVALID);
                ++retiredCount;
            }
        }
        CHECK(retiredCount == retired);
    }

    static void checkGenerations(const Table &table, std::initializer_list<uint32_t> expected) {
        CHECK(table._slots.size() == expected.size());
        std::cout << "  id=" << id(table) << " version=" << version(table) << " generation by slot=[";
        for (size_t i = 0; i < expected.size(); ++i) {
            CHECK(table._slots[i].generation == expected.begin()[i]);
            std::cout << (i == 0 ? "" : ",") << table._slots[i].generation;
        }
        std::cout << "]\n";
    }

    // Observe allocated capacity independently of logical row/slot counts.
    static size_t storageBytes(const Table &table) {
        return table._slots.capacity() * sizeof(Table::Slot) + table._rowToSlot.capacity() * sizeof(uint32_t) +
               table._owners.capacity() * sizeof(const void *) + table._bounds.capacity() * sizeof(Table::Bounds6) +
               (table._layers.capacity() + table._visFlags.capacity()) * sizeof(uint32_t) + table._states.capacity();
    }

    static std::array<uintptr_t, 7> addresses(const Table &table) {
        return {reinterpret_cast<uintptr_t>(table._rowToSlot.data()), reinterpret_cast<uintptr_t>(table._owners.data()),
                reinterpret_cast<uintptr_t>(table._bounds.data()), reinterpret_cast<uintptr_t>(table._layers.data()),
                reinterpret_cast<uintptr_t>(table._visFlags.data()), reinterpret_cast<uintptr_t>(table._states.data()),
                reinterpret_cast<uintptr_t>(table._slots.data())};
    }

    static void checkData(const Table &table, size_t row, const Table::Data &expected) {
        const auto &b = table._bounds.at(row);
        CHECK(b.centerX == expected.bounds.centerX);
        CHECK(b.centerY == expected.bounds.centerY);
        CHECK(b.centerZ == expected.bounds.centerZ);
        CHECK(b.halfX == expected.bounds.halfX);
        CHECK(b.halfY == expected.bounds.halfY);
        CHECK(b.halfZ == expected.bounds.halfZ);
        CHECK(table._layers.at(row) == expected.layer);
        CHECK(table._visFlags.at(row) == expected.visFlags);
        CHECK(table._states.at(row) == expected.state);
    }

    static void checkInserted(const Table &table, Handle handle, char name) {
        CHECK(table.contains(handle));
        const auto row = table._slots[handle.slot].row;
        CHECK(row == table._rowToSlot.size() - 1);
        CHECK(table._owners.at(row) == owner(name));
        checkData(table, row, {});
    }

    static void checkRetainedA(const Table &table, Handle a) {
        checkPartition(table, 1, 0, 0);
        CHECK(table._rowToSlot[0] == a.slot && table._slots[a.slot].generation == a.generation);
        CHECK(table._owners[0] == owner('A'));
        auto expected = sample('A');
        expected.state |= Table::Initialized;
        checkData(table, 0, expected);
    }

    static void show(const Table &table, Handle handle) {
        CHECK(table.contains(handle));
        const auto row = table._slots[handle.slot].row;
        const auto &b = table._bounds[row];
        std::cout << "  owner=" << *static_cast<const char *>(table._owners[row])
                  << " h=(" << handle.tableId << ',' << handle.slot << ',' << handle.generation
                  << ") row=" << row << " bounds=[" << b.centerX << ',' << b.centerY << ','
                  << b.centerZ << ',' << b.halfX << ',' << b.halfY << ',' << b.halfZ
                  << "] layer=" << table._layers[row] << " visFlags=" << table._visFlags[row]
                  << " state=" << +table._states[row] << '\n';
    }

    static void verify(const Table &table, std::string_view order,
                       std::initializer_list<uint32_t> slots,
                       std::initializer_list<uint32_t> generations,
                       std::initializer_list<uint32_t> freeSlots = {}, size_t retired = 0) {
        const auto count = order.size();
        CHECK(table._tableId != 0);
        CHECK(slots.size() == count && generations.size() == count);
        checkPartition(table, count, freeSlots.size(), retired);
        std::cout << "  rows=" << order << " slot:generation=[";
        for (size_t row = 0; row < count; ++row) {
            const auto index = table._rowToSlot[row];
            CHECK(index == slots.begin()[row]);
            const auto &slot = table._slots.at(index);
            CHECK(slot.generation == generations.begin()[row]);
            CHECK(table.contains({table._tableId, index, slot.generation}));
            CHECK(table._owners[row] == owner(order[row]));
            auto expected = sample(order[row]);
            expected.state |= Table::Initialized;
            checkData(table, row, expected);
            std::cout << (row == 0 ? "" : ",") << index << ':' << slot.generation;
        }
        std::cout << "] free=[";
        auto current = table._freeHead;
        for (const auto index : freeSlots) {
            CHECK(current == index);
            const auto &slot = table._slots.at(index);
            std::cout << (current == table._freeHead ? "" : ",") << index;
            current = slot.nextFree;
        }
        CHECK(current == Table::INVALID);
        std::cout << "]\n";
    }

    static void checkRetirement() {
        // Exercise the exact production transition on local slots without
        // changing a live table or lowering the production generation limit.
        uint32_t head = 7;
        Table::Slot last{0, UINT32_MAX, Table::INVALID};
        last.release(3, head);
        CHECK(head == 7 && last.generation == 0);
        CHECK(last.row == Table::INVALID && last.nextFree == Table::INVALID);
        Table::Slot previous{1, UINT32_MAX - 1, Table::INVALID};
        previous.release(4, head);
        CHECK(head == 4 && previous.generation == UINT32_MAX);
        CHECK(previous.row == Table::INVALID && previous.nextFree == 7);
        std::cout << "[slot] max retired, max-1 reusable at max, existing free chain preserved\n";
    }
};

namespace {

using Inspect = InstanceTableTest;

Handle add(Table &table, char name) {
    const Handle handle = table.insert(owner(name));
    Inspect::checkInserted(table, handle, name);
    CHECK(table.write(handle, sample(name)));
    return handle;
}

void c03() {
    std::cout << "[C03] AB -> A -> AD -> ADE -> AE\n";
    Table table;
    add(table, 'A');
    const auto b = add(table, 'B');
    Inspect::verify(table, "AB", {0, 1}, {1, 1});
    CHECK(table.erase(b));
    reject(table, b, "B repeated delete");
    reject(table, {b.tableId, b.slot, b.generation + 1}, "free slot with current generation");
    Inspect::verify(table, "A", {0}, {1}, {1});
    const auto d = add(table, 'D');
    reject(table, b, "B after D reused slot");
    Inspect::verify(table, "AD", {0, 1}, {1, 2});
    const auto e = add(table, 'E');
    Inspect::verify(table, "ADE", {0, 1, 2}, {1, 2, 1});
    CHECK(table.erase(d));
    reject(table, b, "B after E moved");
    reject(table, d, "D after erase");
    Inspect::verify(table, "AE", {0, 2}, {1, 1}, {1});
    Inspect::show(table, e);
}

void moveAndReuse() {
    std::cout << "[reuse] ABCD -> ADC -> ADCE -> ADC -> ADCF\n";
    Table table;
    add(table, 'A');
    const auto b = add(table, 'B');
    add(table, 'C');
    const auto d = add(table, 'D');
    Inspect::verify(table, "ABCD", {0, 1, 2, 3}, {1, 1, 1, 1});
    Inspect::show(table, d);
    CHECK(table.erase(b));
    Inspect::verify(table, "ADC", {0, 3, 2}, {1, 1, 1}, {1});
    Inspect::show(table, d);
    CHECK(table.write(d, sample('F')));
    auto changed = sample('F');
    changed.state |= Table::Initialized;
    Inspect::checkData(table, 1, changed);
    CHECK(table.write(d, sample('D')));
    const auto e = add(table, 'E');
    Inspect::verify(table, "ADCE", {0, 3, 2, 1}, {1, 1, 1, 2});
    Inspect::show(table, e);
    reject(table, b, "old B against E");
    Inspect::verify(table, "ADCE", {0, 3, 2, 1}, {1, 1, 1, 2});
    Inspect::show(table, e);
    CHECK(table.erase(e));
    Inspect::verify(table, "ADC", {0, 3, 2}, {1, 1, 1}, {1});
    const auto f = add(table, 'F');
    reject(table, b, "old B against F");
    reject(table, e, "old E against F");
    Inspect::verify(table, "ADCF", {0, 3, 2, 1}, {1, 1, 1, 3});
    Inspect::show(table, f);
}

void freeChain() {
    std::cout << "[LIFO] ABCD -> ADC -> AC -> ACE -> ACEF\n";
    Table table;
    add(table, 'A');
    const auto b = table.insert(owner('B'));
    Inspect::checkInserted(table, b, 'B');
    add(table, 'C');
    const auto d = add(table, 'D');
    CHECK(table.erase(b));
    // D must bring its Initialized bit into B's previously unfilled row.
    Inspect::verify(table, "ADC", {0, 3, 2}, {1, 1, 1}, {1});
    CHECK(table.erase(d));
    reject(table, b, "double delete B");
    reject(table, d, "double delete D");
    Inspect::verify(table, "AC", {0, 2}, {1, 1}, {3, 1});
    add(table, 'E');
    Inspect::verify(table, "ACE", {0, 2, 3}, {1, 1, 2}, {1});
    add(table, 'F');
    reject(table, b, "B against F");
    reject(table, d, "D against E");
    Inspect::verify(table, "ACEF", {0, 2, 3, 1}, {1, 1, 2, 2});
}

void wrongHandles() {
    std::cout << "[invalid] two live tables and malformed handles\n";
    Table first;
    Table second;
    const auto a = add(first, 'A');
    const auto b = add(second, 'B');
    CHECK(a.tableId != b.tableId && a.slot == b.slot && a.generation == b.generation);
    reject(first, b, "foreign B");
    reject(second, a, "foreign A");
    reject(first, {0, a.slot, a.generation}, "zero table");
    reject(first, {a.tableId, a.slot, 0}, "zero generation");
    reject(first, {a.tableId, UINT32_MAX, a.generation}, "INVALID slot");
    reject(first, {a.tableId, 1, a.generation}, "out of range");
    reject(first, {a.tableId, a.slot, a.generation + 1}, "wrong generation");
    Inspect::verify(first, "A", {0}, {1});
    Inspect::verify(second, "B", {0}, {1});
}

void clearHistory() {
    Table table;
    const auto a = add(table, 'A');
    const auto b = add(table, 'B');
    const auto c = add(table, 'C');
    const auto d = add(table, 'D');
    CHECK(table.erase(b));
    const auto e = add(table, 'E');
    CHECK(table.erase(e));
    const auto f = add(table, 'F');
    std::cout << "[clear] ADCF -> empty -> empty -> A\n";
    Inspect::verify(table, "ADCF", {0, 3, 2, 1}, {1, 1, 1, 3});
    const auto version = Inspect::version(table);
    const auto storage = Inspect::storageBytes(table);
    for (unsigned i = 1; i <= 2; ++i) {
        const auto oldId = Inspect::id(table);
        CHECK(table.clear());
        CHECK(table.isUsable() && Inspect::id(table) != oldId && Inspect::id(table) != a.tableId);
        CHECK(Inspect::version(table) == version + i);
        CHECK(Inspect::storageBytes(table) == storage);
        Inspect::checkPartition(table, 0, 4, 0);
        Inspect::checkGenerations(table, {2, 4, 2, 2});
        reject(table, d, "D after clear");
    }
    const auto rebuilt = add(table, 'A');
    for (const auto old : {a, b, c, d, e, f}) {
        reject(table, old, "history after rebuild");
    }
    reject(table, {a.tableId, rebuilt.slot, rebuilt.generation}, "old table, matching slot and generation");
    CHECK(table.contains(rebuilt));
    Inspect::checkPartition(table, 1, 3, 0);
    Inspect::checkGenerations(table, {2, 4, 2, 2});
    auto expected = sample('A');
    expected.state |= Table::Initialized;
    Inspect::checkData(table, 0, expected);
}

void checkStopped(Table &table, Handle old) {
    CHECK(!table.isUsable());
    Table::Preparation work;
    CHECK(!table.beginPrepare(work) && table.publishAndRead(work).tableId == 0);
    const auto version = Inspect::version(table);
    const auto bytes = Inspect::storageBytes(table);
    CHECK(!table.contains(old) && !table.write(old, sample('B')) && !table.erase(old));
    CHECK(table.insert(owner('C')).tableId == 0 && !table.clear());
    CHECK(!table.isUsable() && Inspect::version(table) == version && Inspect::storageBytes(table) == bytes);
}

void closeTwice(Table &table, Handle old) {
    const auto bytes = Inspect::storageBytes(table);
    CHECK(bytes != 0);
    const auto version = Inspect::version(table);
    std::cout << "  close capacity bytes=" << bytes;
    for (int i = 0; i < 2; ++i) {
        CHECK(table.close());
        CHECK(Inspect::version(table) == version && Inspect::storageBytes(table) == 0);
        Inspect::checkPartition(table, 0, 0, 0);
        checkStopped(table, old);
        std::cout << " -> " << Inspect::storageBytes(table);
    }
    std::cout << " ordinary operations rejected\n";
}

void structureAndClose() {
    std::cout << "[structure] empty clear twice, insert, point write, erase, reuse, close twice\n";
    Table table;
    auto version = Inspect::version(table);
    for (int i = 0; i < 2; ++i) {
        const auto id = Inspect::id(table);
        CHECK(table.clear() && Inspect::id(table) != id);
        CHECK(Inspect::version(table) == ++version);
        Inspect::checkPartition(table, 0, 0, 0);
    }
    const auto a = add(table, 'A');
    CHECK(Inspect::version(table) == ++version);
    CHECK(table.write(a, sample('A')) && Inspect::version(table) == version);
    CHECK(table.erase(a) && Inspect::version(table) == ++version);
    reject(table, a, "deleted A");
    CHECK(Inspect::version(table) == version);
    const auto addresses = Inspect::addresses(table);
    const auto b = add(table, 'B');
    CHECK(Inspect::addresses(table) == addresses && Inspect::version(table) == ++version);
    closeTwice(table, b);
}

void crossTranslationUnits() {
    Table first;
    auto other = makeTableInOtherFile();
    Table last;
    const auto a = add(first, 'A');
    const auto b = add(other, 'B');
    const auto c = add(last, 'C');
    CHECK(a.tableId != b.tableId && b.tableId != c.tableId && a.tableId != c.tableId);
    CHECK(a.slot == b.slot && a.generation == b.generation);
    reject(other, a, "cross-TU A");
    reject(first, b, "cross-TU B");
    CHECK(other.clear());
    for (const auto old : {a, b, c}) {
        CHECK(Inspect::id(other) != old.tableId);
    }
    CHECK(first.contains(a) && last.contains(c));
    std::cout << "[cross-TU] ids=" << a.tableId << ',' << b.tableId << ',' << c.tableId
              << " clear id=" << Inspect::id(other) << '\n';
}

void failedPreparation() {
    Table table;
    const auto a = table.insert(owner('A'));
    const auto b = table.insert(owner('B'));
    CHECK(table.contains(a) && table.contains(b));
    Table::Preparation work;
    std::array<uint32_t, 2> source{1, 2};
    std::array<int, 2> reads{};
    const auto prepare = [&](bool failB) {
        CHECK(table.beginPrepare(work));
        CHECK(work.rowCount() == 2);
        for (uint32_t row = 0; row < work.rowCount(); ++row) {
            ++reads[row];
            if (failB && row == 1) {
                CHECK(table.abortPrepare(work));
                return;
            }
            const char name = OWNERS[row];
            auto data = sample(name);
            data.layer = source[row];
            CHECK(table.prepareRow(work, row, owner(name), data));
        }
    };
    const auto expectPublished = [&](const Table::ReadTicket &ticket) {
        Table::ReadRow rows[2];
        CHECK(table.readRows(ticket, 0, 2, rows));
        CHECK(rows[0].owner == owner('A') && rows[1].owner == owner('B'));
        CHECK(rows[0].data.layer == source[0] && rows[1].data.layer == source[1]);
        std::cout << "[publish] batch=" << ticket.batch << " values=(" << rows[0].data.layer
                  << ',' << rows[1].data.layer << ") bytes=" << work.bytesWritten() << '\n';
        CHECK(table.endRead(ticket));
    };
    prepare(false);
    CHECK(work.bytesWritten() == 66);
    const auto first = table.publishAndRead(work);
    expectPublished(first);
    source = {3, 2};
    prepare(true);
    CHECK(work.bytesWritten() == 4 && !table.isBusy());
    CHECK(table.publishAndRead(work).tableId == 0 && Inspect::batch(table) == first.batch);
    // Test-only inspection proves the mixed state really exists in storage.
    for (size_t row = 0; row < 2; ++row) {
        auto expected = sample(OWNERS[row]);
        expected.layer = source[row];
        expected.state |= Table::Initialized;
        Inspect::checkData(table, row, expected);
    }
    auto guessed = first;
    ++guessed.batch;
    Table::ReadRow rejected[2];
    CHECK(!table.readRows(first, 0, 2, rejected) && !table.readRows(guessed, 0, 2, rejected));
    CHECK(!table.endRead(first) && !table.endRead(guessed));
    std::cout << "[abort] B failed, internal=(3,2) bytes=" << work.bytesWritten()
              << " no ticket, old and guessed reads rejected\n";
    source = {4, 5};
    prepare(false);
    CHECK(reads[0] == 3 && reads[1] == 3 && work.bytesWritten() == 8);
    CHECK(!table.readRows(guessed, 0, 2, rejected));
    const auto retry = table.publishAndRead(work);
    CHECK(retry.batch == first.batch + 1 && retry.structureVersion == first.structureVersion);
    expectPublished(retry);
    std::cout << "[retry] source attempts A=" << reads[0] << " B=" << reads[1] << '\n';
}

void busyRound(Table &table, bool atLimit) {
    const auto a = add(table, 'A');
    const auto b = add(table, 'B');
    const auto c = add(table, 'C');
    CHECK(table.erase(b)); // AC with a free slot. C moved into B's row.
    const auto addresses = Inspect::addresses(table);
    const auto version = Inspect::version(table);
    const auto batch = Inspect::batch(table);
    if (atLimit) {
        CHECK(version == UINT64_MAX && batch == UINT64_MAX - 1);
    }
    Table::Preparation work;
    Table::Preparation nested;
    const auto conflict = [&](uint64_t expectedBatch) {
        CHECK(table.isBusy());
        CHECK(table.insert(owner('D')).tableId == 0);
        CHECK(!table.erase(a) && !table.write(c, sample('F')));
        CHECK(!table.clear() && !table.close());
        CHECK(!table.beginPrepare(nested) && !table.beginPrepare(work));
        CHECK(!table.prepareRow(nested, 0, owner('A'), sample('F')));
        CHECK(!table.abortPrepare(nested));
        CHECK(table.publishAndRead(nested).tableId == 0);
        CHECK(table.isBusy() && table.isUsable());
        CHECK(Inspect::id(table) == a.tableId && Inspect::version(table) == version);
        CHECK(Inspect::batch(table) == expectedBatch && Inspect::addresses(table) == addresses);
        CHECK(table.contains(a) && table.contains(c));
        Inspect::verify(table, "AC", {0, 2}, {1, 1}, {1});
        Inspect::checkGenerations(table, {1, 2, 1});
    };
    CHECK(table.beginPrepare(work));
    CHECK(table.prepareRow(work, 0, owner('A'), sample('A')));
    conflict(batch);
    CHECK(table.prepareRow(work, 1, owner('C'), sample('C')));
    CHECK(table.publishAndRead(nested).tableId == 0);
    const auto ticket = table.publishAndRead(work);
    CHECK(ticket.batch == batch + 1 && ticket.structureVersion == version);
    conflict(ticket.batch);
    CHECK(!table.abortPrepare(work) && table.publishAndRead(work).tableId == 0);
    CHECK(!table.prepareRow(work, 0, owner('A'), sample('F')));
    Table::ReadRow rows[2];
    CHECK(table.readRows(ticket, 0, 2, rows));
    CHECK(rows[0].owner == owner('A') && rows[1].owner == owner('C'));
    CHECK(rows[0].data.layer == 101 && rows[1].data.layer == 103);
    CHECK(table.endRead(ticket) && !table.isBusy());
    CHECK(!table.readRows(ticket, 0, 2, rows) && !table.endRead(ticket));
    std::cout << "[busy] prepare/read conflicts rejected, AC intact, version=" << version
              << " batch=" << ticket.batch << '\n';
    if (!atLimit) {
        const auto d = add(table, 'D');
        CHECK(d.slot == b.slot && d.generation == b.generation + 1);
        return;
    }
    CHECK(table.isUsable() && table.contains(a));
    CHECK(!table.beginPrepare(work));
    checkStopped(table, a);
    CHECK(Inspect::batch(table) == UINT64_MAX && Inspect::version(table) == version);
    CHECK(Inspect::addresses(table) == addresses);
    Inspect::checkPartition(table, 2, 1, 0);
    CHECK(!table.beginPrepare(nested) && !table.abortPrepare(work));
    CHECK(!table.prepareRow(work, 0, owner('A'), sample('A')));
    CHECK(table.publishAndRead(work).tableId == 0);
    CHECK(!table.readRows(ticket, 0, 2, rows) && !table.endRead(ticket));
    std::cout << "[batch] last legal batch read, next prepare stopped before mutation\n";
    closeTwice(table, a);
}

#ifdef CC_INSTANCE_TABLE_TESTS
namespace hooks = instanceTableTest;

void mixedSlots() {
    std::cout << "[mixed] generation limit=3 slots=4\n";
    hooks::maxGeneration = 3;
    hooks::maxSlots = 4;
    Table table;
    auto a = add(table, 'A');
    const auto b = add(table, 'B');
    auto c = add(table, 'C');
    for (uint32_t generation = 2; generation <= 3; ++generation) {
        CHECK(table.erase(a));
        a = add(table, 'A');
        CHECK(a.slot == 0 && a.generation == generation);
    }
    CHECK(table.erase(a));
    reject(table, a, "retired A");
    CHECK(table.contains(b) && table.contains(c));
    const auto d = add(table, 'D');
    CHECK(d.slot == 3);
    for (uint32_t generation = 2; generation <= 3; ++generation) {
        CHECK(table.erase(c));
        c = add(table, 'C');
        CHECK(c.slot == 2 && c.generation == generation);
    }
    CHECK(table.erase(b));
    Inspect::verify(table, "DC", {3, 2}, {1, 3}, {1}, 1);
    Inspect::checkGenerations(table, {0, 2, 3, 1});
    for (int i = 0; i < 2; ++i) {
        const auto id = Inspect::id(table);
        const auto version = Inspect::version(table);
        CHECK(table.clear() && Inspect::id(table) != id && Inspect::version(table) == version + 1);
        Inspect::checkPartition(table, 0, 2, 2);
        Inspect::checkGenerations(table, {0, 2, 0, 2});
        reject(table, c, "retired C");
        reject(table, d, "cleared D");
    }
    const auto e = add(table, 'E');
    const auto f = add(table, 'F');
    CHECK((e.slot == 3 && f.slot == 1) || (e.slot == 1 && f.slot == 3));
    const auto version = Inspect::version(table);
    CHECK(table.insert(owner('A')).tableId == 0);
    CHECK(table.isUsable() && Inspect::version(table) == version);
    Inspect::verify(table, "EF", {e.slot, f.slot}, {2, 2}, {}, 2);
    std::cout << "  4 slots = 2 live + 0 free + 2 retired, new slot rejected\n";
    hooks::maxGeneration = UINT32_MAX;
    hooks::maxSlots = UINT32_MAX;
}

void capacityFailures() {
    Table reuse;
    const auto a = add(reuse, 'A');
    const auto b = add(reuse, 'B');
    CHECK(reuse.erase(b));
    const auto version = Inspect::version(reuse);
    const auto addresses = Inspect::addresses(reuse);
    hooks::maxRows = 1;
    CHECK(reuse.insert(owner('C')).tableId == 0);
    CHECK(reuse.contains(a) && Inspect::version(reuse) == version && Inspect::addresses(reuse) == addresses);
    Inspect::verify(reuse, "A", {0}, {1}, {1});
    hooks::maxRows = UINT32_MAX;
    const auto c = add(reuse, 'C');
    CHECK(c.slot == b.slot && c.generation == b.generation + 1);
    std::cout << "[capacity] row limit preserved free slot, retry C slot=" << c.slot << '\n';

    // A single live row fills each initially reserved vector. Fail before
    // each of the seven actual reserves for the next registration.
    for (int failAt = 0; failAt < 7; ++failAt) {
        Table table;
        const auto original = add(table, 'A');
        const auto before = Inspect::addresses(table);
        const auto oldVersion = Inspect::version(table);
        hooks::reservesBeforeFailure = failAt;
        CHECK(table.insert(owner('B')).tableId == 0);
        hooks::reservesBeforeFailure = -1;
        const auto after = Inspect::addresses(table);
        for (size_t i = 0; i < before.size(); ++i) {
            CHECK((before[i] != after[i]) == (i < static_cast<size_t>(failAt)));
        }
        const auto failedVersion = Inspect::version(table);
        CHECK(failedVersion == oldVersion + (failAt != 0));
        CHECK(table.contains(original));
        Inspect::verify(table, "A", {0}, {1});
        const auto retry = add(table, 'B');
        CHECK(retry.slot == 1 && retry.generation == 1 && table.contains(original));
        CHECK(Inspect::version(table) == failedVersion + 1);
        Inspect::verify(table, "AB", {0, 1}, {1, 1});
        std::cout << "  reserve moved=" << failAt << " version=" << oldVersion << " -> "
                  << failedVersion << " -> " << Inspect::version(table) << " retry OK\n";
    }
}

void versionExhaustion() {
    for (const std::string_view operation : {"insert", "erase", "clear", "retry"}) {
        hooks::initialVersion = operation == "retry" ? UINT64_MAX - 2 : UINT64_MAX - 1;
        Table table;
        hooks::initialVersion = 1;
        const auto a = add(table, 'A');
        if (operation == "retry") {
            hooks::reservesBeforeFailure = 1;
            CHECK(table.insert(owner('B')).tableId == 0);
            hooks::reservesBeforeFailure = -1;
        }
        CHECK(Inspect::version(table) == UINT64_MAX && table.contains(a));
        CHECK(table.write(a, sample('A')));
        CHECK(!table.erase({a.tableId, a.slot, 0}));
        hooks::maxRows = 1;
        CHECK(table.insert(owner('B')).tableId == 0);
        hooks::maxRows = UINT32_MAX;
        CHECK(table.isUsable() && Inspect::version(table) == UINT64_MAX);
        const auto before = Inspect::addresses(table);
        if (operation == "erase") {
            CHECK(!table.erase(a));
        } else if (operation == "clear") {
            CHECK(!table.clear());
        } else {
            CHECK(table.insert(owner('B')).tableId == 0);
        }
        checkStopped(table, a);
        CHECK(Inspect::version(table) == UINT64_MAX && Inspect::addresses(table) == before);
        Inspect::checkRetainedA(table, a);
        std::cout << "[version] last=" << Inspect::version(table) << " next " << operation
                  << " stopped before mutation\n";
        closeTwice(table, a);
    }
}

// This advances the single process-wide source irreversibly. Run it last.
void tableIdExhaustion() {
    Table survivor;
    const auto b = add(survivor, 'B');
    hooks::lastIdFloor = UINT64_MAX - 2;
    auto last = makeTableInOtherFile();
    const auto old = add(last, 'A');
    CHECK(old.tableId == UINT64_MAX - 1);
    CHECK(last.clear());
    const auto a = add(last, 'A');
    CHECK(a.tableId == UINT64_MAX && a.generation == 2);
    reject(last, old, "previous id");
    Table failed;
    checkStopped(failed, a);
    CHECK(failed.close());
    CHECK(failed.close());
    CHECK(last.contains(a) && last.write(a, sample('A')));
    CHECK(survivor.contains(b) && survivor.write(b, sample('B')));
    const auto version = Inspect::version(last);
    const auto before = Inspect::addresses(last);
    CHECK(!last.clear());
    checkStopped(last, a);
    CHECK(Inspect::version(last) == version && Inspect::addresses(last) == before);
    Inspect::checkRetainedA(last, a);
    std::cout << "[id] last=" << a.tableId << " new table rejected, clear stopped, survivor="
              << b.tableId << " live\n";
    closeTwice(last, a);
    CHECK(survivor.contains(b) && survivor.erase(b));
    auto stillFailed = makeTableInOtherFile();
    checkStopped(stillFailed, a);
}
#endif

} // namespace
} // namespace cc::scene

void runInstanceTableTests() {
    using namespace cc::scene;
    c03();
    moveAndReuse();
    freeChain();
    wrongHandles();
    InstanceTableTest::checkRetirement();
    std::cout << "All S2-01b-1 checks passed\n";
    std::cout << "[layout] table=" << sizeof(InstanceTable) << " handle=" << sizeof(Handle)
              << " bounds=" << sizeof(InstanceTable::Bounds6) << " work=" << sizeof(Table::Preparation)
              << " ticket=" << sizeof(Table::ReadTicket) << " outputRow=" << sizeof(Table::ReadRow) << '\n';
    clearHistory();
    structureAndClose();
    crossTranslationUnits();
#ifdef CC_INSTANCE_TABLE_TESTS
    mixedSlots();
    capacityFailures();
    versionExhaustion();
#endif
    runBatchTests();
    failedPreparation();
    Table normal;
    busyRound(normal, false);
#ifdef CC_INSTANCE_TABLE_TESTS
    hooks::initialVersion = UINT64_MAX - 4;
    hooks::initialBatch = UINT64_MAX - 1;
    Table limit;
    hooks::initialVersion = 1;
    hooks::initialBatch = 0;
    busyRound(limit, true);
    tableIdExhaustion();
#endif
    std::cout << "All enabled S2-01b-2 checks passed\n";
    std::cout << "All enabled S2-01b-3 checks passed\n";
}

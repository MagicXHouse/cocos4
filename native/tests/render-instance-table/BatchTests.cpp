#include "TestCheck.h"
#include "scene/instance-table/InstanceTable.h"

#include <limits>
#include <type_traits>

namespace cc::scene {
namespace {

using Table = InstanceTable;
using Work = Table::Preparation;
using Ticket = Table::ReadTicket;
using Row = Table::ReadRow;
static_assert(!std::is_copy_constructible_v<Work> && !std::is_move_constructible_v<Work>);
static_assert(std::is_trivially_copyable_v<Ticket>);

constexpr char A = 'A';
constexpr char B = 'B';

Table::Data value(uint32_t layer) {
    return {{1, 2, 3, 4, 5, 6}, layer, 71, Table::Enabled | Table::HasBounds};
}

void registerPair(Table &table) {
    CHECK(table.insert(&A).tableId != 0);
    CHECK(table.insert(&B).tableId != 0);
}

void checkPair(const Table &table, const Ticket &ticket, uint32_t a, uint32_t b) {
    Row rows[2];
    CHECK(table.readRows(ticket, 0, 2, rows));
    CHECK(rows[0].owner == &A && rows[1].owner == &B);
    CHECK(rows[0].data.layer == a && rows[1].data.layer == b);
    for (const auto &row : rows) {
        const auto &bounds = row.data.bounds;
        CHECK(bounds.centerX == 1 && bounds.centerY == 2 && bounds.centerZ == 3);
        CHECK(bounds.halfX == 4 && bounds.halfY == 5 && bounds.halfZ == 6);
        CHECK(row.data.visFlags == 71);
        CHECK(row.data.state == (Table::Enabled | Table::HasBounds | Table::Initialized));
    }
}

void rejectTicket(Table &table, const Ticket &ticket) {
    Row unchanged{&B, value(999)};
    CHECK(!table.readRows(ticket, 0, 1, &unchanged));
    CHECK(unchanged.owner == &B && unchanged.data.layer == 999);
    CHECK(!table.readRows(ticket, 0, 0, nullptr));
    CHECK(!table.endRead(ticket));
}

void emptyBatch() {
    Table table;
    Work work;
    CHECK(table.beginPrepare(work) && work.rowCount() == 0);
    const auto ticket = table.publishAndRead(work);
    CHECK(ticket.tableId != 0 && ticket.batch != 0 && work.bytesWritten() == 0);
    CHECK(table.readRows(ticket, 0, 0, nullptr));
    Row row;
    CHECK(!table.readRows(ticket, 0, 1, &row));
    CHECK(!table.readRows(ticket, 1, 0, nullptr));
    CHECK(table.endRead(ticket));
    rejectTicket(table, ticket);
    CHECK(table.publishAndRead(work).tableId == 0);
    std::cout << "[empty] zero rows published once, row 0 and expired ticket rejected\n";
}

void ticketChecks() {
    Table left;
    Table right;
    registerPair(left);
    registerPair(right);
    Work work;
    Work other;
    CHECK(left.beginPrepare(work));
    CHECK(!right.beginPrepare(work));
    CHECK(right.beginPrepare(other));
    CHECK(!right.prepareRow(work, 0, &A, value(9)));
    CHECK(!left.abortPrepare(other) && right.publishAndRead(work).tableId == 0);
    CHECK(left.prepareRow(work, 0, &A, value(1)));
    CHECK(left.prepareRow(work, 1, &B, value(2)));
    CHECK(right.prepareRow(other, 0, &A, value(7)));
    CHECK(right.prepareRow(other, 1, &B, value(8)));
    const auto first = left.publishAndRead(work);
    const auto foreign = right.publishAndRead(other);
    CHECK(first.tableId != foreign.tableId && first.structureVersion == foreign.structureVersion && first.batch == foreign.batch);
    rejectTicket(left, foreign);
    rejectTicket(right, first);
    rejectTicket(left, {first.tableId, first.structureVersion + 1, first.batch});
    rejectTicket(left, {first.tableId, first.structureVersion, first.batch + 1});
    rejectTicket(left, {});
    checkPair(left, first, 1, 2);
    checkPair(right, foreign, 7, 8);
    CHECK(right.endRead(foreign) && left.endRead(first));
    rejectTicket(left, first);

    CHECK(left.beginPrepare(work));
    CHECK(left.prepareRow(work, 0, &A, value(1)));
    CHECK(left.prepareRow(work, 1, &B, value(2)));
    const auto second = left.publishAndRead(work);
    CHECK(second.tableId == first.tableId && second.structureVersion == first.structureVersion);
    CHECK(second.batch == first.batch + 1 && work.bytesWritten() == 0);
    rejectTicket(left, first);
    Row row;
    CHECK(!left.readRows(second, 1, UINT32_MAX, &row));
    CHECK(!left.readRows(second, UINT32_MAX, 1, &row));
    CHECK(!left.readRows(second, 0, 1, nullptr));
    CHECK(left.readRows(second, 1, 1, &row) && row.owner == &B && row.data.layer == 2);
    checkPair(left, second, 1, 2);
    CHECK(left.endRead(second));
    rejectTicket(left, second);
    std::cout << "[tickets] unchanged data batch=" << first.batch << " -> " << second.batch
              << " writes=0, foreign/version/batch/old end rejected\n";

    // Both rows have Initialized set, but this attempt only sampled A.
    CHECK(left.beginPrepare(work));
    CHECK(left.prepareRow(work, 0, &A, value(1)));
    CHECK(left.publishAndRead(work).tableId == 0);
    rejectTicket(left, second);

    auto changed = value(1);
    changed.bounds.halfZ = 9;
    changed.visFlags = 13;
    changed.state |= Table::CastShadow;
    CHECK(left.beginPrepare(work));
    CHECK(left.prepareRow(work, 0, &A, changed));
    CHECK(left.prepareRow(work, 1, &B, value(2)));
    CHECK(work.bytesWritten() == 24 + 4 + 1);
    const auto third = left.publishAndRead(work);
    CHECK(third.batch == second.batch + 1);
    CHECK(left.readRows(third, 0, 1, &row));
    CHECK(row.data.bounds.halfZ == 9 && row.data.visFlags == 13 && row.data.layer == 1);
    CHECK(row.data.state == (changed.state | Table::Initialized));
    CHECK(left.endRead(third));
    std::cout << "[columns] changed bounds + visFlags + state bytes=" << work.bytesWritten() << '\n';
}

void incompleteInput() {
    Table table;
    registerPair(table);
    Work work;
    CHECK(table.beginPrepare(work));
    CHECK(table.publishAndRead(work).tableId == 0);
    CHECK(table.beginPrepare(work));
    CHECK(table.prepareRow(work, 0, &A, value(1)));
    CHECK(table.publishAndRead(work).tableId == 0);
    CHECK(!table.prepareRow(work, 1, &B, value(2)));
    CHECK(table.beginPrepare(work));
    CHECK(!table.prepareRow(work, 1, &B, value(2)));
    CHECK(table.publishAndRead(work).tableId == 0);
    CHECK(table.beginPrepare(work));
    CHECK(table.prepareRow(work, 0, &A, value(1)));
    CHECK(!table.prepareRow(work, 0, &A, value(1)));
    CHECK(!table.prepareRow(work, 1, &B, value(2)));
    CHECK(table.publishAndRead(work).tableId == 0);
    CHECK(table.beginPrepare(work));
    CHECK(table.prepareRow(work, 0, &A, value(1)));
    CHECK(!table.prepareRow(work, 1, &A, value(1)));
    CHECK(table.publishAndRead(work).tableId == 0);
    CHECK(table.beginPrepare(work));
    auto bad = value(2);
    bad.bounds.halfY = std::numeric_limits<float>::infinity();
    CHECK(table.prepareRow(work, 0, &A, value(1)));
    CHECK(!table.prepareRow(work, 1, &B, bad));
    CHECK(table.publishAndRead(work).tableId == 0);
    CHECK(!table.isBusy() && table.isUsable());
    std::cout << "[coverage] early finish, missing tail, skip, duplicate, wrong owner, nonfinite rejected\n";
}

} // namespace

void runBatchTests() {
    emptyBatch();
    ticketChecks();
    incompleteInput();
}

} // namespace cc::scene

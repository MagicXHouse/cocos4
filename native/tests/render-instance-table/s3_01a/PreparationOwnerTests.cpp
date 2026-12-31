// Standalone S3-01a checks. Link only InstanceTable.cpp and this file.
#include "scene/instance-table/InstanceTable.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using Table = cc::scene::InstanceTable;
using Work = Table::Preparation;
using Handle = Table::Handle;
using Resolver = bool (Table::*)(const Work &, Handle, const void *, uint32_t &) const noexcept;
static_assert(std::is_same_v<decltype(&Table::resolveForPrepare), Resolver>);

constexpr char A = 'A', B = 'B', C = 'C', D = 'D', E = 'E', M = 'M';
constexpr uint32_t REJECT = UINT32_MAX;
unsigned caseId = 0, checks = 0, probes = 0, rejected = 0;

struct Failure {};
void require(bool ok, const char *condition, int line) {
    ++checks;
    if (!ok) {
        std::cerr << "FAIL case=" << caseId << " line=" << line << " check=" << condition << '\n';
        throw Failure{};
    }
}
#define REQUIRE(expr) require((expr), #expr, __LINE__)

// Compare the representation of the same live work object. No fabrication of
// private preparation state, and no dependence on the offsets of its cursor.
auto workSnapshot(const Work &work) {
    std::array<unsigned char, sizeof(Work)> bytes{};
    std::memcpy(bytes.data(), &work, bytes.size());
    return bytes;
}
} // namespace

namespace cc::scene {
struct InstanceTableTest {
    using T = InstanceTable;

    static uint64_t batch(const T &t) { return t._batch; }

    template <class V>
    static auto column(const V &v) {
        // Snapshot each column by its own length, including in a malformed table.
        std::string bytes;
        if (!v.empty()) bytes.assign(reinterpret_cast<const char *>(v.data()), v.size() * sizeof(v[0]));
        return std::make_tuple(v.data(), v.size(), v.capacity(), std::move(bytes));
    }

    static auto snapshot(const T &t) {
        return std::make_tuple(t._tableId, t._structureVersion, t._batch, t._phase, t._freeHead,
                               column(t._slots), column(t._rowToSlot), column(t._owners),
                               column(t._bounds), column(t._layers), column(t._visFlags), column(t._states));
    }

    // Swap in a temporary fault. Even a failed REQUIRE restores the original
    // storage before unwinding. No prepare, read or publish on malformed data.
    template <class Value, class Probe>
    static void fault(T &t, Value &field, Value temporary, const char *label, Probe probe) {
        const auto original = snapshot(t);
        std::swap(field, temporary);
        try {
            probe(label);
        } catch (...) {
            std::swap(field, temporary);
            throw;
        }
        std::swap(field, temporary);
        REQUIRE(snapshot(t) == original);
    }

    template <class Probe>
    static void malformed(T &t, Handle a, Handle b, Probe probe) {
        const auto lengths = [&](auto &v, const char *name) {
            REQUIRE(v.size() == 2);
            auto copy = v;
            copy.pop_back();
            std::cout << "column=" << name << ' ';
            fault(t, v, std::move(copy), "short", probe);
            copy = v;
            copy.push_back(v.front());
            std::cout << "column=" << name << ' ';
            fault(t, v, std::move(copy), "long", probe);
        };
        lengths(t._rowToSlot, "rowToSlot");
        lengths(t._owners, "owners");
        lengths(t._bounds, "bounds");
        lengths(t._layers, "layers");
        lengths(t._visFlags, "visFlags");
        lengths(t._states, "states");

        // All six lengths agree with one another but disagree with the
        // preparation. Row zero is still in range in every column.
        auto reduced = std::make_tuple(t._rowToSlot, t._owners, t._bounds, t._layers, t._visFlags, t._states);
        std::apply([](auto &...v) { (v.pop_back(), ...); }, reduced);
        auto columns = std::tie(t._rowToSlot, t._owners, t._bounds, t._layers, t._visFlags, t._states);
        auto shortColumns = std::apply([](auto &...v) { return std::tie(v...); }, reduced);
        fault(t, columns, shortColumns, "all-six-short", probe);

        auto &row = t._slots.at(a.slot).row;
        auto &reverse = t._rowToSlot.at(0);
        REQUIRE(row == 0 && reverse == a.slot && t._slots.at(b.slot).row == 1);
        fault(t, reverse, b.slot, "reverse-other-slot", probe);
        fault(t, reverse, UINT32_MAX, "reverse-invalid", probe);
        fault(t, row, uint32_t{1}, "forward-other-row", probe);
        fault(t, row, uint32_t{2}, "forward-past-end", probe);
        fault(t, row, UINT32_MAX, "forward-invalid", probe);
    }
};
} // namespace cc::scene

namespace {
using Observe = cc::scene::InstanceTableTest;

Handle add(Table &t, const char *owner, uint32_t slot, uint32_t generation = 1) {
    const auto h = t.insert(owner);
    REQUIRE(h.tableId != 0 && h.slot == slot && h.generation == generation);
    return h;
}

// Expected rows come from registration history, never from table internals.
// The non-index sentinel is different from both zero and UINT32_MAX.
uint32_t probe(const Table &t, const Work &work, Handle h, const char *owner, uint32_t expected,
               const char *label, unsigned previousProbe = 0) {
    const auto before = Observe::snapshot(t);
    const auto workBefore = workSnapshot(work);
    const uint32_t sentinel = 0xA50C0000U + ++probes;
    uint32_t row = sentinel;
    const bool want = expected != REJECT;
    const auto wantRow = want ? expected : sentinel;
    std::cout << "case=" << caseId << " probe=" << probes << " input=" << label
              << " H=" << h.tableId << '/' << h.slot << '/' << h.generation
              << " owner=" << (owner ? *owner : '-') << " expected=" << want << '/' << wantRow << std::flush;
    const bool actual = t.resolveForPrepare(work, h, owner, row);
    const bool sameTable = Observe::snapshot(t) == before;
    const bool sameWork = workSnapshot(work) == workBefore;
    std::cout << " actual=" << actual << '/' << row << " unchanged=" << sameTable << '/' << sameWork
              << " sentinel=" << sentinel << " bytes=" << work.bytesWritten() << " rows=" << work.rowCount()
              << " prior=" << previousProbe << '\n';
    REQUIRE(actual == want);
    REQUIRE(row == wantRow);
    REQUIRE(sameTable);
    REQUIRE(sameWork);
    if (!actual) ++rejected;
    return row;
}

Table::Data sample(char id) {
    const auto n = static_cast<uint32_t>(id);
    const auto x = static_cast<float>(n);
    return {{x, x + 1, x + 2, x + 3, x + 4, x + 5}, 100U + n, 200U + n,
            static_cast<uint8_t>(Table::Enabled | Table::HasNode | Table::HasBounds |
                                 (id == B ? static_cast<int>(Table::CastShadow) : 0))};
}

void fill(Table &t, Work &work, uint32_t row, const char &id) {
    REQUIRE(t.nextOwner(work) == &id);
    REQUIRE(t.prepareRow(work, row, &id, sample(id)));
}

void checkData(const Table::ReadRow &row, const char &id, uint32_t layer = 0) {
    auto expected = sample(id);
    if (layer != 0) expected.layer = layer;
    REQUIRE(row.owner == &id);
    REQUIRE(std::memcmp(&row.data.bounds, &expected.bounds, sizeof(expected.bounds)) == 0);
    REQUIRE(row.data.layer == expected.layer);
    REQUIRE(row.data.visFlags == expected.visFlags);
    REQUIRE(row.data.state == (expected.state | Table::Initialized));
}

void initial() {
    Table t;
    const auto a = add(t, &A, 0);
    const auto b = add(t, &B, 1);
    Work w;
    REQUIRE(t.beginPrepare(w));
    probe(t, w, a, &A, 0, "first-A");
    probe(t, w, b, &B, 1, "first-B");
    REQUIRE(t.nextOwner(w) == &A && w.bytesWritten() == 0 && w.rowCount() == 2);
    REQUIRE(t.abortPrepare(w));
}

struct Four {
    Table t;
    const Handle a = add(t, &A, 0);
    const Handle b = add(t, &B, 1);
    const Handle c = add(t, &C, 2);
    const Handle d = add(t, &D, 3);
};

void arbitraryOrder() {
    Four f;
    Work w;
    REQUIRE(f.t.beginPrepare(w));
    probe(f.t, w, f.d, &D, 3, "D");
    probe(f.t, w, f.b, &B, 1, "B");
    probe(f.t, w, f.a, &A, 0, "A");
    probe(f.t, w, f.c, &C, 2, "C");
    probe(f.t, w, f.d, &D, 3, "repeat-D");
    fill(f.t, w, 0, A);
    probe(f.t, w, f.a, &A, REJECT, "filled-A", 8);
    probe(f.t, w, f.c, &C, REJECT, "pending-C", 9);
    REQUIRE(w.bytesWritten() == 33);
    fill(f.t, w, 1, B);
    fill(f.t, w, 2, C);
    fill(f.t, w, 3, D);
    probe(f.t, w, f.b, &B, REJECT, "complete-before-publish", 10);
    REQUIRE(w.bytesWritten() == 132 && f.t.nextOwner(w) == nullptr);
    const auto ticket = f.t.publishAndRead(w);
    Table::ReadRow rows[4]{};
    REQUIRE(f.t.readRows(ticket, 0, 4, rows));
    checkData(rows[0], A);
    checkData(rows[1], B);
    checkData(rows[2], C);
    checkData(rows[3], D);
    REQUIRE(f.t.endRead(ticket));
}

void removeMiddle() {
    Four f;
    REQUIRE(f.t.write(f.d, sample(D)));
    REQUIRE(f.t.eraseIfOwner(f.b, &B));
    Work w;
    REQUIRE(f.t.beginPrepare(w) && w.rowCount() == 3);
    probe(f.t, w, f.a, &A, 0, "ADC-A");
    probe(f.t, w, f.d, &D, 1, "ADC-original-D");
    probe(f.t, w, f.c, &C, 2, "ADC-C");
    probe(f.t, w, f.b, &B, REJECT, "removed-B");
    probe(f.t, w, f.b, &D, REJECT, "removed-B-D-owner");
    probe(f.t, w, {f.b.tableId, 1, 2}, &B, REJECT, "free-slot");
    REQUIRE(f.t.abortPrepare(w));
}

void reuseSlot() {
    Four f;
    REQUIRE(f.t.eraseIfOwner(f.b, &B));
    const auto e = add(f.t, &E, 1, 2);
    REQUIRE(e.tableId == f.b.tableId);
    Work w;
    REQUIRE(f.t.beginPrepare(w) && w.rowCount() == 4);
    probe(f.t, w, f.a, &A, 0, "ADCE-A");
    probe(f.t, w, f.c, &C, 2, "ADCE-C");
    probe(f.t, w, f.d, &D, 1, "ADCE-original-D");
    probe(f.t, w, e, &E, 3, "ADCE-new-E");
    probe(f.t, w, f.b, &B, REJECT, "old-B");
    probe(f.t, w, f.b, &E, REJECT, "old-B-E-owner");
    REQUIRE(f.t.abortPrepare(w));
}

void sameAddress() {
    Table t;
    const auto old = add(t, &M, 0);
    REQUIRE(t.erase(old));
    const auto current = add(t, &M, 0, 2);
    Work w;
    REQUIRE(t.beginPrepare(w));
    probe(t, w, old, &M, REJECT, "same-address-stale");
    probe(t, w, current, &M, 0, "same-address-live");
    REQUIRE(t.abortPrepare(w) && t.clear());
    const auto fresh = add(t, &M, 0, 3);
    REQUIRE(fresh.tableId != current.tableId && t.beginPrepare(w));
    probe(t, w, current, &M, REJECT, "before-clear");
    probe(t, w, fresh, &M, 0, "after-clear");
    REQUIRE(t.abortPrepare(w));
}

void foreignTable() {
    Table left, right;
    const auto a = add(left, &A, 0);
    const auto other = add(right, &A, 0);
    REQUIRE(a.tableId != other.tableId);
    Work w, v;
    REQUIRE(left.beginPrepare(w) && right.beginPrepare(v));
    probe(left, w, other, &A, REJECT, "right-H-on-left");
    probe(right, v, a, &A, REJECT, "left-H-on-right");
    probe(left, w, a, &A, 0, "left-live");
    probe(right, v, other, &A, 0, "right-live");
    REQUIRE(left.abortPrepare(w) && right.abortPrepare(v));
}

void malformedHandle() {
    Table t;
    const auto a = add(t, &A, 0);
    const auto b = add(t, &B, 1);
    Work w;
    REQUIRE(t.beginPrepare(w));
    probe(t, w, {}, &A, REJECT, "default");
    probe(t, w, {0, 0, 1}, &A, REJECT, "zero-table");
    probe(t, w, {a.tableId + 1, 0, 1}, &A, REJECT, "wrong-table");
    probe(t, w, {a.tableId, 2, 1}, &A, REJECT, "past-last-slot");
    probe(t, w, {a.tableId, UINT32_MAX, 1}, &A, REJECT, "invalid-slot");
    probe(t, w, {a.tableId, 0, 0}, &A, REJECT, "zero-generation");
    probe(t, w, {a.tableId, 0, 2}, &A, REJECT, "future-generation");
    probe(t, w, {a.tableId, b.slot, 1}, &A, REJECT, "other-live-slot");
    probe(t, w, a, &A, 0, "original");
    REQUIRE(t.abortPrepare(w));
}

void ownerMismatch() {
    Table t;
    const auto a = add(t, &A, 0);
    add(t, &B, 1);
    const auto empty = add(t, nullptr, 2);
    Work w;
    REQUIRE(t.beginPrepare(w));
    probe(t, w, a, nullptr, REJECT, "null-expected");
    probe(t, w, a, &B, REJECT, "wrong-member");
    probe(t, w, a, &M, REJECT, "nonmember");
    probe(t, w, empty, &A, REJECT, "null-stored");
    probe(t, w, empty, nullptr, REJECT, "both-null");
    const char anotherA = 'A';
    REQUIRE(anotherA == A && &anotherA != &A);
    probe(t, w, a, &anotherA, REJECT, "same-value-distinct-address");
    probe(t, w, a, &A, 0, "independent-A");
    REQUIRE(t.abortPrepare(w));
}

void wrongPreparation() {
    Table t, other, empty;
    const auto a = add(t, &A, 0);
    const auto b = add(other, &B, 0);
    Work w, v, idle;
    probe(t, w, a, &A, REJECT, "writable");
    REQUIRE(t.beginPrepare(w) && other.beginPrepare(v));
    probe(t, idle, a, &A, REJECT, "idle-work");
    probe(t, v, a, &A, REJECT, "foreign-work");
    probe(other, w, b, &B, REJECT, "foreign-work-reversed");
    probe(t, w, a, &A, 0, "own-work");
    probe(other, v, b, &B, 0, "other-own-work");
    REQUIRE(t.abortPrepare(w) && other.abortPrepare(v));
    REQUIRE(t.close());
    probe(t, w, a, &A, REJECT, "closed");
    REQUIRE(empty.beginPrepare(idle) && idle.rowCount() == 0);
    probe(empty, idle, {}, &A, REJECT, "empty-table");
    const auto ticket = empty.publishAndRead(idle);
    REQUIRE(ticket.batch == 1 && empty.endRead(ticket));
}

// A rejected lookup leaves a live preparation. Its caller owns the abort.
// Both the old and a predicted ticket must fail even after a partial write.
void cannotRead(Table &t, Table::ReadTicket last, Handle a) {
    auto predicted = last;
    ++predicted.batch;
    for (const auto &ticket : {last, predicted}) {
        Table::ReadRow rows[2]{{&M, {}}, {&E, {}}};
        REQUIRE(!t.readRows(ticket, 0, 2, rows));
        REQUIRE(!t.readHandle(ticket, a, rows[0]));
        REQUIRE(rows[0].owner == &M && rows[1].owner == &E);
        REQUIRE(!t.endRead(ticket));
    }
    REQUIRE(Observe::batch(t) == last.batch);
}

void putLayer(Table &t, Work &w, uint32_t row, const char &id, uint32_t layer) {
    auto data = sample(id);
    data.layer = layer;
    REQUIRE(t.nextOwner(w) == &id);
    REQUIRE(t.prepareRow(w, row, &id, data));
}

void abortAndRetry(bool partial) {
    Table t;
    const auto a = add(t, &A, 0);
    const auto b = add(t, &B, 1);
    Work w;
    REQUIRE(t.beginPrepare(w));
    fill(t, w, 0, A);
    fill(t, w, 1, B);
    const auto last = t.publishAndRead(w);
    REQUIRE(last.batch == 1 && t.endRead(last));

    REQUIRE(t.beginPrepare(w));
    probe(t, w, a, &A, 0, "verify-first-A");
    if (partial) {
        probe(t, w, b, &B, 1, "verify-before-partial");
        putLayer(t, w, 0, A, 303);
        probe(t, w, b, &B, REJECT, "after-one-row");
    } else {
        probe(t, w, b, &C, REJECT, "identity-failure");
    }
    REQUIRE(t.isBusy() && w.bytesWritten() == (partial ? 4U : 0U));
    REQUIRE(t.nextOwner(w) == (partial ? &B : &A));
    cannotRead(t, last, a);
    REQUIRE(t.abortPrepare(w));
    REQUIRE(!t.isBusy() && !t.abortPrepare(w));
    REQUIRE(t.publishAndRead(w).tableId == 0);
    cannotRead(t, last, a);
    std::cout << "T10 rejected=" << (partial ? "post-row" : "wrong-owner")
              << " activeBeforeAbort=1 explicitAbort=1 failedTicket=0 readable=0 batch="
              << Observe::batch(t) << '\n';

    REQUIRE(t.beginPrepare(w) && w.bytesWritten() == 0 && t.nextOwner(w) == &A);
    probe(t, w, a, &A, 0, "retry-A");
    probe(t, w, b, &B, 1, "retry-B");
    putLayer(t, w, 0, A, 404);
    cannotRead(t, last, a);
    putLayer(t, w, 1, B, 505);
    REQUIRE(w.bytesWritten() == 8);
    const auto next = t.publishAndRead(w);
    REQUIRE(next.tableId == last.tableId && next.structureVersion == last.structureVersion);
    REQUIRE(next.batch == last.batch + 1);
    Table::ReadRow rows[2]{};
    REQUIRE(!t.readRows(last, 0, 2, rows));
    REQUIRE(t.readRows(next, 0, 2, rows));
    checkData(rows[0], A, 404);
    checkData(rows[1], B, 505);
    std::cout << "T10 retry batch=" << next.batch << " rows=AB layers=" << rows[0].data.layer
              << ',' << rows[1].data.layer << " bytes=" << w.bytesWritten() << '\n';
    REQUIRE(t.endRead(next));
}

void expiredPreparation() {
    Table t;
    const auto a = add(t, &A, 0);
    Work aborted, incomplete, published, fresh;
    REQUIRE(t.beginPrepare(aborted));
    REQUIRE(t.abortPrepare(aborted));
    probe(t, aborted, a, &A, REJECT, "after-abort");
    REQUIRE(t.beginPrepare(incomplete));
    REQUIRE(t.publishAndRead(incomplete).tableId == 0);
    probe(t, incomplete, a, &A, REJECT, "failed-publication");
    REQUIRE(t.beginPrepare(published));
    fill(t, published, 0, A);
    const auto ticket = t.publishAndRead(published);
    REQUIRE(ticket.batch == 1);
    probe(t, published, a, &A, REJECT, "read-phase");
    Table::ReadRow row;
    REQUIRE(t.readHandle(ticket, a, row));
    checkData(row, A);
    REQUIRE(t.endRead(ticket));
    probe(t, published, a, &A, REJECT, "after-read");
    REQUIRE(t.beginPrepare(fresh));
    probe(t, aborted, a, &A, REJECT, "abort-replay");
    probe(t, incomplete, a, &A, REJECT, "failed-replay");
    probe(t, published, a, &A, REJECT, "published-replay");
    probe(t, fresh, a, &A, 0, "fresh-work");
    REQUIRE(t.abortPrepare(fresh));
    abortAndRetry(false);
    abortAndRetry(true);
}

void malformedStorage() {
    Table t;
    const auto a = add(t, &A, 0);
    const auto b = add(t, &B, 1);
    REQUIRE(t.write(a, sample(A)) && t.write(b, sample(B)));
    Work w;
    REQUIRE(t.beginPrepare(w));
    // A remains in row zero for each length fault. A mere bounds check on
    // the requested row would miss a shortened or oversized column.
    Observe::malformed(t, a, b, [&](const char *label) {
        REQUIRE(w.rowCount() == 2);
        probe(t, w, a, &A, REJECT, label);
    });
    probe(t, w, a, &A, 0, "restored-A");
    probe(t, w, b, &B, 1, "restored-B");
    fill(t, w, 0, A);
    fill(t, w, 1, B);
    REQUIRE(w.bytesWritten() == 0);
    const auto ticket = t.publishAndRead(w);
    Table::ReadRow rows[2]{};
    REQUIRE(t.readRows(ticket, 0, 2, rows));
    checkData(rows[0], A);
    checkData(rows[1], B);
    REQUIRE(t.endRead(ticket));
}

// A legacy-only item has no handle. Owners and handles are supplied by the
// fixture at registration, independently of the container's dense storage.
struct Member {
    const char *owner;
    const Handle *handle;
    uint32_t row = REJECT;
};

struct Difference {
    std::string field;
    std::size_t position;
    std::string expected;
    std::string actual;
};

std::string identity(const Member &m) {
    if (!m.handle) return "special";
    const auto &h = *m.handle;
    return std::to_string(h.tableId) + '/' + std::to_string(h.slot) + '/' + std::to_string(h.generation);
}

// This is a caller-side check. Repeating a single lookup is legal.
Difference compareList(const std::vector<Member> &expected, const std::vector<Member> &actual) {
    std::array<bool, 4> seen{};
    for (std::size_t i = 0; i < expected.size(); ++i) {
        const auto &want = expected[i];
        if (i == actual.size()) return {"missing", i, std::string(1, *want.owner), "end"};
        const auto &got = actual[i];
        if (got.handle) {
            if (got.row >= seen.size()) return {"range", i, "0..3", std::to_string(got.row)};
            if (seen[got.row]) return {"duplicate", i, "unused", std::to_string(got.row)};
            seen[got.row] = true;
        }
        if (want.owner != got.owner) {
            return {"order", i, std::string(1, *want.owner), std::string(1, *got.owner)};
        }
        if (identity(want) != identity(got)) return {"identity", i, identity(want), identity(got)};
        if (want.row != got.row) return {"row", i, std::to_string(want.row), std::to_string(got.row)};
    }
    if (actual.size() != expected.size()) return {"extra", expected.size(), "end", "member"};
    for (std::size_t r = 0; r < seen.size(); ++r) {
        if (!seen[r]) return {"coverage", expected.size(), std::to_string(r), "absent"};
    }
    return {};
}

void mixedList(bool wrongExpectation) {
    const char x = 'X';
    Table t;
    const auto a = add(t, &A, 0);
    const auto b = add(t, &B, 1);
    const auto c = add(t, &C, 2);
    const auto d = add(t, &D, 3);
    std::vector<Member> scene{{&A, &a}, {&x, nullptr}, {&B, &b}, {&C, &c}, {&D, &d}};
    REQUIRE(t.eraseIfOwner(b, &B));
    scene.erase(scene.begin() + 2);
    const auto e = add(t, &E, 1, 2);
    scene.push_back({&E, &e});
    const std::vector<Member> expected{{&A, &a, 0}, {&x, nullptr}, {&C, &c, wrongExpectation ? 1U : 2U},
                                       {&D, &d, 1}, {&E, &e, 3}};
    Work w;
    REQUIRE(t.beginPrepare(w) && w.rowCount() == 4);
    const std::array<const char *, 4> dense{&A, &D, &C, &E};
    for (auto &m : scene) {
        if (!m.handle) {
            REQUIRE(m.owner == &x);
            continue;
        }
        uint32_t row = 0;
        while (row < dense.size() && dense[row] != m.owner) ++row;
        REQUIRE(row < dense.size());
        m.row = probe(t, w, *m.handle, m.owner, row, "mixed");
    }
    const auto first = compareList(expected, scene);
    if (!first.field.empty()) {
        const auto &member = first.position < scene.size() ? scene[first.position] : expected.at(first.position);
        std::cerr << "FAIL T12 first-difference field=" << first.field << " position=" << first.position
                  << " owner=" << *member.owner << " H=" << identity(member)
                  << " expected=" << first.expected << " actual=" << first.actual << '\n';
        REQUIRE(t.abortPrepare(w));
        throw Failure{};
    }
    std::array<uint32_t, 4> positions{};
    std::string order;
    for (uint32_t i = 0; i < scene.size(); ++i) {
        order += *scene[i].owner;
        if (scene[i].handle) positions.at(scene[i].row) = i;
    }
    const std::array<uint32_t, 4> oldPositions{0, 3, 2, 4};
    REQUIRE(order == "AXCDE" && positions == oldPositions);
    std::cout << "T12 legacy=AXBCD->AXCD->" << order << " rows=0,-,2,1,3 denseToOld=0,3,2,4\n";

    const auto detect = [&](const std::vector<Member> &changed, const Difference &want) {
        const auto got = compareList(expected, changed);
        std::cout << "T12 injected=" << want.field << " detected=" << got.field << " position=" << got.position
                  << " expected=" << got.expected << " actual=" << got.actual << '\n';
        REQUIRE(got.field == want.field && got.position == want.position);
        REQUIRE(got.expected == want.expected && got.actual == want.actual);
    };
    auto changed = scene;
    changed[4] = scene[3];
    changed[4].row = probe(t, w, d, &D, 1, "duplicate-D-legal-lookup");
    detect(changed, {"duplicate", 4, "unused", "1"});
    changed = scene;
    changed.pop_back();
    detect(changed, {"missing", 4, "E", "end"});
    changed = scene;
    std::swap(changed[2], changed[3]);
    detect(changed, {"order", 2, "C", "D"});
    changed = scene;
    std::swap(changed[2].row, changed[3].row);
    detect(changed, {"row", 2, "2", "1"});
    changed = scene;
    changed[2].handle = &d;
    detect(changed, {"identity", 2, identity(scene[2]), identity(scene[3])});
    probe(t, w, d, &C, REJECT, "mixed-D-with-C-owner");
    REQUIRE(w.bytesWritten() == 0 && t.nextOwner(w) == &A);
    for (uint32_t i = 0; i < dense.size(); ++i) fill(t, w, i, *dense[i]);
    const auto ticket = t.publishAndRead(w);
    Table::ReadRow rows[4]{};
    REQUIRE(t.readRows(ticket, 0, 4, rows));
    for (std::size_t i = 0; i < dense.size(); ++i) checkData(rows[i], *dense[i]);
    REQUIRE(t.endRead(ticket));
    std::cout << "T12 published=ADCE unique=4 special=1\n";
}

void continueAndPublish() {
    Table t;
    const auto a = add(t, &A, 0);
    const auto b = add(t, &B, 1);
    Work w;
    uint64_t version = 0;
    for (uint64_t batch = 1; batch <= 2; ++batch) {
        REQUIRE(t.beginPrepare(w));
        fill(t, w, 0, A);
        const uint64_t bytes = batch == 1 ? 33 : 0;
        REQUIRE(w.bytesWritten() == bytes && w.rowCount() == 2);
        probe(t, w, b, &A, REJECT, "mid-wrong-owner");
        probe(t, w, {a.tableId, a.slot, 2}, &A, REJECT, "mid-wrong-generation");
        probe(t, w, a, &A, REJECT, "mid-A", batch == 1 ? 83 : 87);
        probe(t, w, b, &B, REJECT, "mid-B", batch == 1 ? 84 : 88);
        REQUIRE(w.bytesWritten() == bytes && t.nextOwner(w) == &B);
        fill(t, w, 1, B);
        REQUIRE(w.bytesWritten() == 2 * bytes && t.nextOwner(w) == nullptr);
        const auto ticket = t.publishAndRead(w);
        if (batch == 1) version = ticket.structureVersion;
        REQUIRE(version != 0 && ticket.structureVersion == version);
        REQUIRE(ticket.tableId == a.tableId && ticket.batch == batch);
        Table::ReadRow rows[2]{};
        REQUIRE(t.readRows(ticket, 0, 2, rows));
        checkData(rows[0], A);
        checkData(rows[1], B);
        REQUIRE(t.endRead(ticket));
        std::cout << "batch=" << ticket.batch << " version=" << version
                  << " bytes=" << w.bytesWritten() << " rows=AB\n";
    }
    mixedList(false);
}

void run(unsigned id, const char *name, void (*test)()) {
    caseId = id;
    const auto startChecks = checks, startProbes = probes, startRejected = rejected;
    test();
    std::cout << "PASS case=" << id << " name=" << name << " checks=" << checks - startChecks
              << " probes=" << probes - startProbes << " rejected=" << rejected - startRejected << '\n';
}
} // namespace

int main(int argc, char **argv) {
    try {
        // This mode runs in a separate process. An undetected fault must
        // never be mistaken for the expected first-difference exit (1).
        if (argc == 2 && std::string(argv[1]) == "--wrong-expected") {
            caseId = 12;
            mixedList(true);
            return 2;
        }
        if (argc != 1) return 2;
        run(1, "initial", initial);
        run(2, "arbitrary-order", arbitraryOrder);
        run(3, "remove-middle", removeMiddle);
        run(4, "reuse-slot", reuseSlot);
        run(5, "same-address", sameAddress);
        run(6, "foreign-table", foreignTable);
        run(7, "malformed-handle", malformedHandle);
        run(8, "owner-mismatch", ownerMismatch);
        run(9, "wrong-preparation", wrongPreparation);
        run(10, "expired-preparation", expiredPreparation);
        run(11, "malformed-storage", malformedStorage);
        run(12, "continue-and-publish", continueAndPublish);
        std::cout << "PASS cases=12 checks=" << checks << " probes=" << probes
                  << " rejected=" << rejected << '\n';
        return 0;
    } catch (const Failure &) {
        return 1;
    }
}

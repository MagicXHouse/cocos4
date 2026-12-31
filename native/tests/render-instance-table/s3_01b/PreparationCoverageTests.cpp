// Standalone Windows x64 test. Link only this file and InstanceTable.cpp.
// Model fields do not exist in the input views. Identity comes from insertion
// history, order from a separate list, and expected rows from paper fixtures.
#include "scene/instance-table/PreparationCoverage.h"

#include <array>
#include <cstring>
#include <iostream>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace cc::scene {
struct InstanceTableTest {
    using T = InstanceTable;
    static uint64_t version(const T &t) { return t._structureVersion; }
    static uint64_t batch(const T &t) { return t._batch; }
    static uint64_t id(const T &t) { return t._tableId; }
    template <class V>
    static auto column(const V &v) {
        std::string bytes;
        if (!v.empty()) bytes.assign(reinterpret_cast<const char *>(v.data()), v.size() * sizeof(v[0]));
        return std::make_tuple(v.data(), v.size(), v.capacity(), std::move(bytes));
    }
    static auto state(const T &t) {
        return std::make_tuple(id(t), version(t), batch(t), t._phase, t._freeHead,
                               column(t._slots), column(t._rowToSlot), column(t._owners),
                               column(t._bounds), column(t._layers), column(t._visFlags), column(t._states));
    }
};
} // namespace cc::scene

namespace {
using Table = cc::scene::InstanceTable;
using Inspect = cc::scene::InstanceTableTest;
using Coverage = cc::scene::PreparationCoverage;
using Work = Table::Preparation;
using H = Table::Handle;
using Ticket = Table::ReadTicket;
using Reg = Coverage::Registration;
using Kind = Coverage::Kind;
using Owners = std::vector<const void *>;
using Entries = std::vector<Reg>;
using Map = std::vector<uint32_t>;
constexpr uint32_t NONE = UINT32_MAX;
constexpr std::size_t LIMIT = SIZE_MAX / sizeof(uint32_t);
static_assert(sizeof(std::size_t) == 8);

struct Failure {};
struct AccessMismatch {};
bool wrongAccess = false;
unsigned group = 0, checks = 0, successes = 0, rejections = 0, differences = 0;
std::string step;
void require(bool test, const char *expr, int line) {
    ++checks;
    if (!test) {
        std::cerr << "FAIL group=" << group << " step=" << step << " line=" << line << " check=" << expr << '\n';
        throw Failure{};
    }
}
#define CHECK(expr) require((expr), #expr, __LINE__)

std::string identity(H h) {
    return std::to_string(h.tableId) + "/" + std::to_string(h.slot) + "/" + std::to_string(h.generation);
}
auto snapshot(const Work &w) {
    std::array<unsigned char, sizeof(w)> bytes{};
    std::memcpy(bytes.data(), &w, bytes.size());
    return bytes;
}

// The sole source of synthetic field values is used after Coverage::begin.
Table::Data fields(char id) {
    float x = static_cast<float>(id);
    uint32_t n = static_cast<uint32_t>(id);
    return {{x, x + 1, x + 2, x + 3, x + 4, x + 5}, 100 + n, 200 + n,
            static_cast<uint8_t>(Table::HasNode | Table::HasBounds | (n & 1U))};
}

struct Input {
    Owners owners;
    Entries entries;
};

// A constant-time virtual tail makes huge counts safe. The first virtual
// entry is invalid. A rejected size must not even index the real prefix.
template <class T>
struct View {
    const std::vector<T> &prefix;
    std::size_t count;
    mutable std::size_t calls = 0;
    mutable bool outside = false;
    std::size_t size() const noexcept { return count; }
    T operator[](std::size_t i) const noexcept {
        ++calls;
        if (i >= count) outside = true;
        return i < prefix.size() && i < count ? prefix[i] : T{};
    }
};

struct Item {
    const char *owner;
    H handle;
    uint32_t position;
    uint32_t row;
};
using List = std::vector<Item>;
struct Diff {
    std::string field;
    std::size_t at;
    std::string expected, actual;
};
Diff compare(const List &want, const List &got) {
    for (std::size_t i = 0; i < want.size(); ++i) {
        const Item &a = want[i];
        if (i == got.size()) return {"missing", i, std::string(1, *a.owner), "end"};
        const Item &b = got[i];
        if (a.owner != b.owner) return {"owner", i, std::string(1, *a.owner), std::string(1, *b.owner)};
        if (a.position != b.position) return {"position", i, std::to_string(a.position), std::to_string(b.position)};
        if (identity(a.handle) != identity(b.handle)) return {"identity", i, identity(a.handle), identity(b.handle)};
        if (a.row != b.row) return {"row", i, std::to_string(a.row), std::to_string(b.row)};
    }
    if (got.size() > want.size()) return {"extra", want.size(), "end", std::string(1, *got[want.size()].owner)};
    return {};
}
void describe(std::ostream &s, const Diff &d, const Item &item) {
    s << "first-difference field=" << d.field << " position=" << d.at << " owner=" << *item.owner
      << " row=" << item.row << " expected=" << d.expected << " actual=" << d.actual << '\n';
}
void expectDiff(const List &want, const List &got, const Diff &expected) {
    const auto first = compare(want, got);
    if (!first.field.empty()) describe(std::cout, first, got.at(first.at));
    CHECK(first.field == expected.field && first.at == expected.at);
    CHECK(first.expected == expected.expected && first.actual == expected.actual);
    ++differences;
}

enum class Stage { Before, Acquired, Building };
struct Fixture {
    Table table;
    std::array<char, 26> tokens{};
    std::array<H, 26> history{};
    std::array<uint32_t, 10> buffer{};
    uint64_t published = 0;
    Ticket last{};
    explicit Fixture(const std::string &initial = "") {
        for (unsigned i = 0; i < tokens.size(); ++i) tokens[i] = static_cast<char>('A' + i);
        for (unsigned i = 0; i < buffer.size(); ++i) buffer[i] = 0xC0010000U + i;
        uint32_t slot = 0;
        for (char id : initial) add(id, slot++, 1);
    }
    const char *ptr(char c) const { return &tokens.at(c - 'A'); }
    H key(char c) const { return history.at(c - 'A'); }
    void add(char c, uint32_t slot, uint32_t generation) {
        H h = table.insert(ptr(c));
        CHECK(h.tableId != 0 && h.tableId == Inspect::id(table));
        CHECK(h.slot == slot && h.generation == generation);
        history.at(c - 'A') = h;
    }
    void removeB() {
        CHECK(table.eraseIfOwner(key('B'), ptr('B')));
        CHECK(!table.contains(key('B')) && table.contains(key('D')));
    }
    void replaceB() {
        removeB();
        add('E', 1, 2);
    }
    Reg entry(char c) const {
        Kind kind = c == 'X' ? Kind::Excluded : c == 'Y' ? Kind::EmptyNull :
                    c == 'Z' ? Kind::EmptyZero : Kind::Static;
        return {ptr(c), kind, key(c)};
    }
    Input input(const std::string &legacy, const std::string &registration) const {
        Input in;
        for (char c : legacy) in.owners.push_back(ptr(c));
        for (char c : registration) in.entries.push_back(entry(c));
        return in;
    }
    // Caller-owned storage has a leading guard, up to eight output slots,
    // and a trailing guard. Compare every untouched word, including old maps.
    uint32_t *scratch() { return buffer.data() + 1; }
    void verifyRead(Ticket t, const std::string &dense) {
        std::array<Table::ReadRow, 8> rows{};
        CHECK(dense.size() <= rows.size());
        CHECK(table.readRows(t, 0, static_cast<uint32_t>(dense.size()), rows.data()));
        CHECK(!table.readRows(t, static_cast<uint32_t>(dense.size()), 1, rows.data()));
        for (std::size_t i = 0; i < dense.size(); ++i) {
            const char c = dense[i];
            Table::ReadRow one{};
            CHECK(table.readHandle(t, key(c), one));
            const auto data = fields(c);
            for (const auto &row : {rows[i], one}) {
                CHECK(row.owner == ptr(c));
                CHECK(std::memcmp(&data.bounds, &row.data.bounds, sizeof(data.bounds)) == 0);
                CHECK(row.data.layer == data.layer && row.data.visFlags == data.visFlags);
                CHECK(row.data.state == (data.state | Table::Initialized));
            }
        }
    }
    void expired(Work &w) {
        uint32_t row = 7788;
        CHECK(!table.resolveForPrepare(w, key('A'), ptr('A'), row) && row == 7788);
        CHECK(table.nextOwner(w) == nullptr && !table.abortPrepare(w));
        CHECK(table.publishAndRead(w).tableId == 0);
    }
    void fill(Work &w, const std::string &dense, uint32_t first = 0) {
        for (uint32_t i = first; i < dense.size(); ++i) {
            char c = dense[i];
            CHECK(table.nextOwner(w) == ptr(c));
            CHECK(table.prepareRow(w, i, ptr(c), fields(c)));
            uint32_t row = 9977;
            CHECK(!table.resolveForPrepare(w, key(c), ptr(c), row) && row == 9977);
            CHECK(!table.resolveForPrepare(w, key(dense.back()), ptr(dense.back()), row) && row == 9977);
        }
        CHECK(table.nextOwner(w) == nullptr);
    }
    Ticket publish(Work &w, const std::string &dense) {
        auto t = table.publishAndRead(w);
        CHECK(t.tableId != 0 && t.tableId == Inspect::id(table));
        CHECK(t.structureVersion == Inspect::version(table) && t.batch == published + 1);
        CHECK(!table.readRows(last, 0, 0, nullptr));
        ++published;
        last = t;
        expired(w);
        verifyRead(t, dense);
        return t;
    }
    void end(Ticket t) {
        CHECK(table.endRead(t));
        CHECK(!table.readRows(t, 0, 0, nullptr) && !table.endRead(t));
        CHECK(!table.isBusy() && Inspect::batch(table) == published);
    }
    void accept(Work &w, const std::string &legacy, const std::string &dense, const Map &expected,
                std::size_t capacity = 8, bool nullMap = false) {
        const auto in = input(legacy, legacy);
        auto guarded = buffer;
        CHECK(expected.size() == dense.size() && capacity <= 8 && expected.size() <= capacity);
        const auto version = Inspect::version(table);
        const bool ok = Coverage::begin(table, w, in.owners, in.entries, nullMap ? nullptr : scratch(), capacity);
        std::cout << "accept group=" << group << " step=" << step << " old=" << legacy << " dense=" << dense
                  << " capacity=" << capacity << " version=" << version << " expected=1 actual=" << ok << '\n';
        CHECK(ok && table.isBusy() && w.rowCount() == dense.size() && w.bytesWritten() == 0);
        CHECK(Inspect::version(table) == version && Inspect::batch(table) == published);
        CHECK(table.nextOwner(w) == (dense.empty() ? nullptr : ptr(dense.front())));
        std::array<bool, 26> seen{};
        std::cout << "rowToOld";
        for (uint32_t i = 0; i < dense.size(); ++i) {
            uint32_t pos = buffer.at(i + 1);
            guarded.at(i + 1) = expected.at(i);
            std::cout << ' ' << i << '=' << expected[i] << '/' << pos;
            CHECK(pos == expected[i] && pos < legacy.size() && !seen.at(pos));
            seen[pos] = true;
            CHECK(legacy[pos] == dense[i] && in.owners[pos] == ptr(dense[i]));
            const auto &e = in.entries[pos];
            CHECK(e.kind == Kind::Static && e.owner == ptr(dense[i]) && identity(e.handle) == identity(key(dense[i])));
            uint32_t row = NONE;
            CHECK(table.resolveForPrepare(w, key(dense[i]), ptr(dense[i]), row) && row == i);
        }
        std::cout << '\n';
        for (std::size_t i = 0; i < legacy.size(); ++i) CHECK(seen.at(i) == (dense.find(legacy[i]) != std::string::npos));
        CHECK(guarded == buffer && w.bytesWritten() == 0);
        ++successes;
    }
    void cycle(const std::string &legacy, const std::string &dense, const Map &expected,
               std::size_t capacity = 8, bool nullMap = false, uint64_t bytes = UINT64_MAX) {
        Work w;
        accept(w, legacy, dense, expected, capacity, nullMap);
        fill(w, dense);
        if (bytes != UINT64_MAX) CHECK(w.bytesWritten() == bytes);
        // Never consult scratch for ordering after the handoff ends.
        const auto ticket = publish(w, dense);
        end(ticket);
        std::cout << "published batch=" << ticket.batch << " bytes=" << w.bytesWritten()
                  << " readback=" << dense << " ended=1\n";
    }
    void reject(const std::string &label, const Input &in, Stage stage, uint32_t rows,
                std::size_t cap = 8, bool nullMap = false, Work *outer = nullptr,
                std::size_t virtualLength = 0, std::size_t expectedVisits = 0) {
        step = label;
        Work local;
        Work &w = outer ? *outer : local;
        const auto pre = Inspect::state(table);
        const auto oldWork = snapshot(w);
        auto guard = buffer;
        CHECK(rows <= 8);
        if (stage == Stage::Building) {
            for (uint32_t i = 0; i < rows; ++i) guard.at(i + 1) = NONE;
        }
        const View<const void *> owners{in.owners, virtualLength ? virtualLength : in.owners.size()};
        const View<Reg> regs{in.entries, virtualLength ? virtualLength : in.entries.size()};
        const bool ok = Coverage::begin(table, w, owners, regs, nullMap ? nullptr : scratch(), cap);
        std::cout << "reject group=" << group << " step=" << label << " expected=0 actual=" << ok
                  << " expectedStage=" << (stage == Stage::Before ? "pre" : stage == Stage::Acquired ? "acquired" : "building")
                  << " count=" << owners.size() << '/' << regs.size() << " indexed=" << owners.calls << '/' << regs.calls
                  << " cap=" << cap << " null=" << nullMap << " workRows=" << w.rowCount()
                  << " scratchMatch=" << (guard == buffer) << " stateMatch=" << (pre == Inspect::state(table))
                  << " batch=" << Inspect::batch(table) << '\n';
        std::cout << "scratch expected/actual";
        for (std::size_t i = 0; i < guard.size(); ++i) std::cout << ' ' << guard[i] << '/' << buffer[i];
        std::cout << '\n';
        CHECK(!ok && !owners.outside && !regs.outside);
        CHECK(guard == buffer && pre == Inspect::state(table));
        CHECK(Inspect::batch(table) == published);
        if (stage == Stage::Before) CHECK(snapshot(w) == oldWork);
        else CHECK(w.rowCount() == rows && w.bytesWritten() == 0);
        if (stage != Stage::Building) CHECK(owners.calls == 0 && regs.calls == 0);
        else {
            if (wrongAccess && label == "only-tableId@2") expectedVisits = 2;
            if (owners.calls != expectedVisits || regs.calls != expectedVisits) {
                std::cerr << "FAIL first-difference step=" << label << " field=visits expected="
                          << expectedVisits << " actual=" << owners.calls << '/' << regs.calls << '\n';
                throw AccessMismatch{};
            }
            CHECK(expectedVisits != 0 && owners.calls == expectedVisits && regs.calls == expectedVisits);
        }
        if (!outer) {
            expired(w);
            if (!table.isBusy()) {
                const Ticket next{Inspect::id(table), Inspect::version(table), published + 1};
                for (const auto &t : {last, next}) {
                    CHECK(!table.readRows(t, 0, 0, nullptr));
                    Table::ReadRow row{};
                    CHECK(!table.readHandle(t, key('A'), row) && !table.endRead(t));
                }
            }
        }
        CHECK(pre == Inspect::state(table));
        ++rejections;
    }
    void mixedRetry() { cycle("AXCDE", "ADCE", {0, 3, 2, 4}); }
    void mixedReject(const std::string &label, const Input &bad, std::size_t visits) {
        reject(label, bad, Stage::Building, 4, 8, false, nullptr, 0, visits);
        mixedRetry();
    }
};

void normal() {
    Fixture one("A");
    one.cycle("A", "A", {0}, 1, false, 33);
    one.cycle("A", "A", {0}, 1, false, 0);
    Fixture f("ABC");
    f.cycle("CAB", "ABC", {1, 2, 0}, 3, false, 99);
    f.cycle("BCA", "ABC", {2, 0, 1}, 8, false, 0);
    f.cycle("ABC", "ABC", {0, 1, 2}, 8, false, 0);
}

void history() {
    Fixture f("ABCD");
    const auto d = f.key('D');
    f.cycle("AXBCD", "ABCD", {0, 2, 3, 4}, 4, false, 132);
    f.removeB();
    CHECK(identity(f.key('D')) == identity(d));
    f.cycle("AXCD", "ADC", {0, 3, 2}, 4, false, 0);
    f.add('E', 1, 2);
    f.cycle("AXCDE", "ADCE", {0, 3, 2, 4}, 4, false, 33);
    const auto version = Inspect::version(f.table);
    f.cycle("ACDE", "ADCE", {0, 2, 1, 3}, 8, false, 0);
    f.cycle("XACDE", "ADCE", {1, 3, 2, 4});
    f.mixedRetry();
    f.cycle("AYCXDEZ", "ADCE", {0, 4, 2, 5});
    f.cycle("AXCYDEZ", "ADCE", {0, 4, 2, 5});
    CHECK(Inspect::version(f.table) == version);
}

void invalidLists() {
    Fixture f("ABCD");
    f.replaceB();
    f.mixedRetry();
    f.mixedReject("extra-D@5", f.input("AXCDED", "AXCDED"), 6);
    f.mixedReject("missing-E@4", f.input("AXCD", "AXCD"), 4);
    f.mixedReject("duplicate-D-for-E@4", f.input("AXCDD", "AXCDD"), 5);
    f.mixedReject("missing-C-special@2", f.input("AXYDE", "AXYDE"), 5);
    auto in = f.input("AXCDE", "AXCDE");
    in.entries[2].owner = f.ptr('D');
    f.mixedReject("C-owner-D@2", in, 3);
    in = f.input("AXCDE", "AXCDE");
    in.entries[4].handle = f.key('B');
    f.mixedReject("old-B-with-E@4", in, 5);
    f.mixedReject("removed-B@4", f.input("AXCDB", "AXCDB"), 5);
    Fixture reuse("A");
    const auto stale = reuse.input("A", "A");
    CHECK(reuse.table.eraseIfOwner(reuse.key('A'), reuse.ptr('A')));
    reuse.add('A', 0, 2);
    reuse.reject("same-address@0", stale, Stage::Building, 1, 8, false, nullptr, 0, 1);
    reuse.cycle("A", "A", {0});
}

List paper(const Fixture &f) {
    return {{f.ptr('A'), f.key('A'), 0, 0}, {f.ptr('X'), {}, 1, NONE}, {f.ptr('C'), f.key('C'), 2, 2},
            {f.ptr('D'), f.key('D'), 3, 1}, {f.ptr('E'), f.key('E'), 4, 3}};
}

// Reconstruct a fixture list from the supplied registration order, with
// independent paper row numbers. No resolver result supplies expected data.
List projected(const Input &in, const Map &rows) {
    List view;
    CHECK(in.entries.size() == rows.size());
    for (uint32_t i = 0; i < rows.size(); ++i) {
        const auto &e = in.entries[i];
        view.push_back({static_cast<const char *>(e.owner), e.handle, i, rows[i]});
    }
    return view;
}

void order() {
    Fixture f("ABCD");
    f.replaceB();
    const auto expected = paper(f);
    const auto swapped = f.input("AXCDE", "AXDCE");
    auto changed = projected(swapped, {0, NONE, 1, 2, 3});
    expectDiff(expected, changed, {"owner", 2, "C", "D"});
    f.mixedReject("swapped-registration-pairs@2", swapped, 3);
    auto bad = f.input("AXCDE", "AXCDE");
    std::swap(bad.entries[2].handle, bad.entries[3].handle);
    f.mixedReject("keys-swapped@2", bad, 3);
    changed = expected;
    changed[2].position = 3;
    expectDiff(expected, changed, {"position", 2, "2", "3"});
    changed = expected;
    changed[2].row = 1;
    expectDiff(expected, changed, {"row", 2, "2", "1"});
    // If both views move together, only the independently protected scene
    // order can distinguish a forged pair of views from a legitimate reorder.
    f.cycle("AXDCE", "ADCE", {0, 2, 3, 4});
}

void identities() {
    Fixture f("ABCD"), other("ABC");
    f.replaceB();
    const auto expected = paper(f);
    const auto c = f.key('C');
    CHECK(c.slot == 2 && c.generation == 1 && other.key('C').tableId != c.tableId);
    for (bool tableOnly : {true, false}) {
        auto in = f.input("AXCDE", "AXCDE");
        H &h = in.entries[2].handle;
        if (tableOnly) h.tableId = other.key('C').tableId;
        else ++h.generation;
        const auto changed = projected(in, {0, NONE, 2, 1, 3});
        CHECK(changed[2].owner == f.ptr('C') && changed[2].position == 2 && changed[2].row == 2 && h.slot == 2);
        const std::string want = std::to_string(c.tableId) + "/2/1";
        const std::string got = tableOnly ? std::to_string(other.key('C').tableId) + "/2/1"
                                          : std::to_string(c.tableId) + "/2/2";
        expectDiff(expected, changed, {"identity", 2, want, got});
        f.mixedReject(tableOnly ? "only-tableId@2" : "only-generation@2", in, 3);
    }
}

void special() {
    Fixture empty;
    empty.cycle("", "", {}, 0, true, 0);
    empty.cycle("XYZ", "", {}, 0, true, 0);
    empty.cycle("ZYX", "", {}, 8, false, 0);
    Fixture f("AB");
    f.cycle("YAZBX", "AB", {1, 3}, 2, false, 66);
    f.cycle("XYBZA", "AB", {4, 2}, 2, false, 0);
    empty.reject("registration-on-empty@0", f.input("A", "A"), Stage::Building, 0, 0, true, nullptr, 0, 1);
    empty.cycle("", "", {}, 0, true);
    f.reject("empty-on-live", f.input("", ""), Stage::Acquired, 2);
    f.cycle("AB", "AB", {0, 1});
    f.reject("all-special-on-live", f.input("XYZ", "XYZ"), Stage::Building, 2, 8, false, nullptr, 0, 3);
    f.cycle("AB", "AB", {0, 1});
}

void malformed() {
    Fixture f("ABCD");
    f.replaceB();
    auto good = f.input("AXCDE", "AXCDE");
    for (Kind kind : {Kind::Unknown, Kind::Revoked, static_cast<Kind>(255)}) {
        auto in = good;
        in.entries[1].kind = kind;
        f.mixedReject("kind-" + std::to_string(static_cast<unsigned>(kind)) + "@1", in, 2);
    }
    for (const char specialId : {'X', 'Y', 'Z'}) {
        const std::string legacy = std::string("A") + specialId + "CDE";
        int n = 0;
        for (H broken : {H{f.key('A').tableId, NONE, 0}, H{0, 0, 0}, H{0, NONE, 1}, f.key('A')}) {
            auto in = f.input(legacy, legacy);
            in.entries[1].handle = broken;
            f.mixedReject(std::string("bad-key-") + specialId + "-" + std::to_string(++n) + "@1", in, 2);
        }
    }
    auto in = good;
    in.entries[2].handle = {};
    f.mixedReject("static-empty@2", in, 3);
    in.entries[2].handle = {0, 2, 1};
    f.mixedReject("static-table-zero@2", in, 3);
    in.entries[2].handle = {f.key('A').tableId, NONE, 1};
    f.mixedReject("static-slot-invalid@2", in, 3);
    in.entries[2].handle = {f.key('A').tableId, 2, 0};
    f.mixedReject("static-generation-zero@2", in, 3);
    for (unsigned i : {1U, 2U}) {
        in = good;
        in.owners[i] = nullptr;
        f.mixedReject("null-old@" + std::to_string(i), in, i + 1);
        in.entries[i].owner = nullptr;
        f.mixedReject("both-null@" + std::to_string(i), in, i + 1);
        in.owners[i] = good.owners[i];
        f.mixedReject("null-registration@" + std::to_string(i), in, i + 1);
    }
    char anotherC = 'C';
    in = good;
    in.owners[2] = in.entries[2].owner = &anotherC;
    f.mixedReject("same-value-wrong-address@2", in, 3);
    in = good;
    in.entries[1].owner = f.ptr('Y');
    f.mixedReject("special-wrong-owner@1", in, 2);
}

void boundaries() {
    Fixture f("ABCD");
    f.replaceB();
    f.mixedRetry();
    const auto in = f.input("AXCDE", "AXCDE");
    f.reject("short-registration", f.input("AXCDE", "AXCD"), Stage::Before, 4);
    f.mixedRetry();
    f.reject("short-list", f.input("AXCD", "AXCDE"), Stage::Before, 4);
    f.mixedRetry();
    f.reject("null-positive", in, Stage::Before, 4, 4, true);
    f.mixedRetry();
    f.reject("too-many-positions", in, Stage::Before, 4, 8, false, nullptr, std::size_t{NONE} + 1);
    f.mixedRetry();
    f.reject("size-max", in, Stage::Before, 4, 8, false, nullptr, SIZE_MAX);
    f.mixedRetry();
    // The actual writable range is at most four words. Test arithmetic
    // rejection without allocating or indexing the advertised capacity.
    f.reject("multiply-overflow", in, Stage::Before, 4, LIMIT + 1);
    f.mixedRetry();
    f.reject("capacity-max", in, Stage::Before, 4, SIZE_MAX);
    f.mixedRetry();
    // The largest representable count enters inspection. The first item
    // after the short prefix is null, so this does not scan billions of items.
    f.reject("max-count-virtual-null@5", in, Stage::Building, 4, 8, false, nullptr, NONE, 6);
    f.mixedRetry();
    Fixture empty;
    empty.reject("empty-null-positive", empty.input("", ""), Stage::Before, 0, 1, true);
    empty.cycle("", "", {}, 0, true);
}

void capacity() {
    Fixture f("ABCD");
    f.replaceB();
    const auto in = f.input("AXCDE", "AXCDE");
    f.cycle("AXCDE", "ADCE", {0, 3, 2, 4}, 4);
    f.reject("one-short", in, Stage::Acquired, 4, 3);
    f.mixedRetry();
    f.reject("zero-capacity", in, Stage::Acquired, 4, 0);
    f.mixedRetry();
    f.reject("zero-null", in, Stage::Acquired, 4, 0, true);
    f.mixedRetry();
    f.reject("too-few-positions", f.input("AXC", "AXC"), Stage::Acquired, 4, 4);
    f.mixedRetry();
    Fixture empty;
    empty.cycle("X", "", {}, 0);
    empty.cycle("", "", {}, 0);
}

void busy() {
    Fixture f("AB"), other("AB"), empty;
    const auto in = f.input("BA", "BA");
    const auto none = empty.input("", "");
    Work w;
    f.accept(w, "BA", "AB", {1, 0});
    f.reject("same-work", in, Stage::Before, 2, 8, false, &w);
    f.reject("nested-fresh", in, Stage::Before, 2);
    f.reject("nested-empty", none, Stage::Before, 2, 0, true, &w);
    CHECK(f.table.nextOwner(w) == f.ptr('A'));
    CHECK(f.table.prepareRow(w, 0, f.ptr('A'), fields('A')));
    CHECK(w.bytesWritten() == 33);
    f.reject("after-first", in, Stage::Before, 2, 8, false, &w);
    f.reject("outer-null-cap", in, Stage::Before, 2, 1, true, &w);
    other.reject("work-of-another-table", other.input("AB", "AB"), Stage::Before, 2, 8, false, &w);
    empty.reject("foreign-empty", none, Stage::Before, 0, 0, true, &w);
    CHECK(f.table.nextOwner(w) == f.ptr('B') && w.bytesWritten() == 33);
    f.fill(w, "AB", 1);
    const auto ticket = f.publish(w, "AB");
    f.reject("reading", in, Stage::Before, 2);
    f.reject("reading-empty", none, Stage::Before, 2, 0, true);
    f.verifyRead(ticket, "AB");
    f.end(ticket);
    f.cycle("BA", "AB", {1, 0}, 2, false, 0);
    other.cycle("AB", "AB", {0, 1});
    empty.accept(w, "", "", {}, 0, true);
    empty.reject("zero-reentry", none, Stage::Before, 0, 0, true, &w);
    empty.reject("zero-new-work", none, Stage::Before, 0, 0, true);
    const auto zero = empty.publish(w, "");
    empty.reject("zero-reading", none, Stage::Before, 0, 0, true);
    empty.verifyRead(zero, "");
    empty.end(zero);
    empty.cycle("XYZ", "", {}, 0, true);
    CHECK(other.table.close());
    other.reject("closed", other.input("AB", "AB"), Stage::Before, 0);
    other.reject("closed-empty", none, Stage::Before, 0, 0, true);
    CHECK(!other.table.isUsable());
}

void lifetime() {
    Fixture f("ABCD");
    f.replaceB();
    f.mixedRetry();
    Work w;
    f.accept(w, "ACDE", "ADCE", {0, 2, 1, 3});
    CHECK(f.table.abortPrepare(w));
    f.expired(w);
    CHECK(!f.table.isBusy() && Inspect::batch(f.table) == 1);
    CHECK(!f.table.readRows(f.last, 0, 0, nullptr));
    // Reuse storage only as scratch. The old words cannot authorize use.
    f.accept(w, "XACDE", "ADCE", {1, 3, 2, 4});
    CHECK(f.table.prepareRow(w, 0, f.ptr('A'), fields('A')) && w.bytesWritten() == 0);
    f.reject("same-value-reentry", f.input("AXCDE", "AXCDE"), Stage::Before, 4, 8, false, &w);
    CHECK(f.table.nextOwner(w) == f.ptr('D'));
    CHECK(f.table.abortPrepare(w));
    f.expired(w);
    f.mixedRetry();
    f.reject("prior-good-buffer", f.input("ACDE", "ACDE"), Stage::Acquired, 4, 2);
    f.cycle("ACDE", "ADCE", {0, 2, 1, 3});
    // Failure on the final entry, after three assignments, must discard
    // the entire attempted range including any unused slot.
    auto bad = f.input("AXCDE", "AXCDE");
    bad.entries[4].handle = f.key('B');
    f.mixedReject("partial-last@4", bad, 5);
    f.reject("bad-first@0", f.input("AXCDE", "DXCDE"), Stage::Building, 4, 8, false, nullptr, 0, 1);
    f.mixedRetry();
}

int isolated() {
    Fixture f("ABCD");
    f.replaceB();
    Work w;
    f.accept(w, "AXCDE", "ADCE", {0, 3, 2, 4});
    List expected = paper(f);
    expected[2].handle.generation = 2; // intentional, isolated wrong expectation
    const auto in = f.input("AXCDE", "AXCDE");
    List actual;
    for (uint32_t i = 0; i < in.owners.size(); ++i) {
        uint32_t row = NONE;
        for (uint32_t r = 0; r < w.rowCount(); ++r) {
            if (f.scratch()[r] == i) row = r;
        }
        actual.push_back({static_cast<const char *>(in.owners[i]), in.entries[i].handle, i, row});
    }
    const auto first = compare(expected, actual);
    CHECK(f.table.abortPrepare(w));
    if (first.field.empty()) return 0;
    std::cerr << "FAIL isolated ";
    describe(std::cerr, first, actual.at(first.at));
    return 1;
}

void run(unsigned n, const char *name, void (*test)()) {
    group = n;
    step = name;
    const auto start = checks, ok = successes, no = rejections, diffs = differences;
    test();
    std::cout << "PASS group=" << group << " name=" << name << " checks=" << checks - start
              << " accepted=" << successes - ok << " rejected=" << rejections - no
              << " differences=" << differences - diffs << '\n';
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "--wrong-expected") return isolated();
        if (argc == 2 && std::string(argv[1]) == "--wrong-access") {
            wrongAccess = true;
            identities();
            return 0;
        }
        if (argc != 1) return 2;
        run(1, "normal", normal);
        run(2, "history", history);
        run(3, "invalid-lists", invalidLists);
        run(4, "order", order);
        run(5, "identities", identities);
        run(6, "special", special);
        run(7, "malformed", malformed);
        run(8, "boundaries", boundaries);
        run(9, "capacity", capacity);
        run(10, "busy", busy);
        run(11, "lifetime", lifetime);
        std::cout << "PASS groups=11 checks=" << checks << " accepted=" << successes
                  << " rejected=" << rejections << " differences=" << differences << '\n';
        return 0;
    } catch (const AccessMismatch &) {
        return wrongAccess ? 1 : 2;
    } catch (const Failure &) {
        return 2;
    }
}

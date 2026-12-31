// Standalone Windows x64, C++17. Link only InstanceTable.cpp.
// Success traces and costs are literal expectations from the registration
// histories below. Never use the production scratch map to build an oracle.
#include "scene/instance-table/ScenePreparation.h"

#include <array>
#include <cstring>
#include <iostream>
#include <limits>
#include <string>
#include <tuple>

namespace cc::scene {
struct InstanceTableTest {
    static uint64_t id(const InstanceTable &t) { return t._tableId; }
    static uint64_t batch(const InstanceTable &t) { return t._batch; }
    static uint64_t version(const InstanceTable &t) { return t._structureVersion; }
    static auto &layers(InstanceTable &t) { return t._layers; }
};
} // namespace cc::scene

namespace {
using T = cc::scene::InstanceTable;
using P = cc::scene::ScenePreparation;
using I = cc::scene::InstanceTableTest;
using K = P::Kind;
using H = T::Handle;
using Data = T::Data;
using Ticket = T::ReadTicket;
using Row = T::ReadRow;
using Group = P::Group;
static_assert(sizeof(void *) == 8 && sizeof(P::Key) == 8 && sizeof(K) == 1);

struct Failure {};
struct Isolated {};
unsigned checks{}, group{}, samples{}, denied{}, published{}, verified{};
std::string step;
void require(bool pass, const char *expr, int line) {
    ++checks;
    if (!pass) {
        std::cerr << "FAIL group=" << group << " step=" << step << " line=" << line << " check=" << expr << '\n';
        throw Failure{};
    }
}
#define CHECK(expr) require((expr), #expr, __LINE__)

struct Metrics {
    uint64_t requests{}, batches{}, inspected{}, changed{}, bytes{};
};
using Delta = std::array<uint64_t, 6>;
constexpr Delta BEFORE{}, INVALID{1, 0, 0, 0, 0, 0};
void print(const Delta &d) {
    std::cout << d[0] << '/' << d[1] << '/' << d[2] << '/' << d[3] << '/' << d[4] << '/' << d[5];
}

struct Token {
    char name;
    Data values;
};
Data marker(unsigned n) {
    const float x = static_cast<float>(n * 10);
    return {{x, x + 1, x + 2, x + 3, x + 4, x + 5}, n + 100, n + 200, static_cast<uint8_t>(n & 15)};
}
bool matches(const Row &row, const Token *token, const Data &d) noexcept {
    return row.owner == token && std::memcmp(&row.data.bounds, &d.bounds, sizeof(d.bounds)) == 0 &&
           row.data.layer == d.layer && row.data.visFlags == d.visFlags && row.data.state == (d.state | T::Initialized);
}
struct Columns {
    std::vector<const Token *> owners;
    std::vector<P::Key> keys;
    std::vector<K> kinds;
    uint64_t tableId{};
};

// No logging allocation, field access or reentry from the owner projection.
// Indices are digits, sampled objects are letters, and ! denotes Verify.
struct Trace {
    std::array<char, 128> log{};
    std::size_t used{};
    bool safe{true};
    unsigned fields{}, verifies{}, checkedRows{};
    void put(char c) noexcept {
        if (used >= log.size()) safe = false;
        else log[used++] = c;
    }
};
struct View {
    const std::vector<const Token *> &list;
    Trace &trace;
    std::size_t size() const noexcept { return list.size(); }
    const Token *operator[](std::size_t i) const noexcept {
        if (i >= list.size() || i >= 10) {
            trace.safe = false;
            return nullptr;
        }
        trace.put(static_cast<char>('0' + i));
        return list[i];
    }
};

enum class Fault { None, Field, Infinite, Verify };
struct World {
    T table;
    P prep;
    Columns in;
    Metrics metrics;
    std::array<Token, 26> tokens{};
    std::array<Data, 26> gold{};
    std::array<H, 26> history{};
    std::array<uint64_t, 26> receipts{};
    uint64_t serial{};
    World(Group &g, uint64_t lifetime, const std::string &legacy = "") : prep(g, lifetime) {
        for (unsigned i = 0; i < tokens.size(); ++i) {
            tokens[i] = {static_cast<char>('A' + i), marker(i + 1)};
            gold[i] = marker(i + 1);
        }
        for (char c : legacy) add(c);
    }
    Token *ptr(char c) { return &tokens.at(c - 'A'); }
    H key(char c) const { return history.at(c - 'A'); }
    uint64_t receipt(char c) const { return receipts.at(c - 'A'); }
    std::string order() const {
        std::string result;
        for (const auto *p : in.owners) result += p->name;
        return result;
    }
    void add(char c) {
        const auto kind = c == 'X' ? K::Excluded : c == 'Y' ? K::EmptyNull : c == 'Z' ? K::EmptyZero : K::Static;
        const auto position = in.owners.size();
        CHECK(order().find(c) == std::string::npos);
        in.owners.push_back(ptr(c));
        const uint64_t number = kind == K::Static ? 0 : ++serial;
        CHECK(prep.added(position, kind, ptr(c), number));
        H h{};
        if (kind == K::Static) {
            h = table.insert(ptr(c));
            CHECK(h.tableId && h.tableId == I::id(table) && h.generation && h.slot != UINT32_MAX);
            if (in.tableId) CHECK(h.tableId == in.tableId);
            in.tableId = h.tableId;
        }
        history.at(c - 'A') = h;
        receipts.at(c - 'A') = number;
        in.keys.push_back({h.slot, h.generation});
        in.kinds.push_back(kind);
    }
    // Mirror the public mutation boundary. Only the table checks the static
    // owner's address at revocation. A pending erase is never sampled.
    void remove(char c, bool credential = true) {
        const std::size_t p = order().find(c);
        CHECK(p < in.owners.size() && in.owners[p] == ptr(c));
        const auto number = receipt(c);
        if (in.kinds[p] == K::Static) CHECK(table.eraseIfOwner(key(c), ptr(c)));
        CHECK(prep.revoke(p, in.kinds[p], ptr(c), credential ? &number : nullptr));
        in.keys.erase(in.keys.begin() + p);
        in.kinds.erase(in.kinds.begin() + p);
        in.owners.erase(in.owners.begin() + p);
    }
    void mixed() {
        CHECK(order() == "AXBCD");
        remove('B');
        add('E');
        CHECK(order() == "AXCDE");
    }
    // Independent expected dense IDs, exact read trace and metric increments.
    // The callback never retains a ticket or reads outside the active borrow.
    void sample(const std::string &label, const Columns &arg, bool reuse, bool expected,
                const std::string &dense, const std::string &want, const Delta &delta,
                Fault fault = Fault::None, bool intentional = false) {
        step = label;
        const auto before = metrics;
        const auto version = I::version(table);
        const auto batch = I::batch(table);
        const auto busy = table.isBusy();
        Trace trace;
        const auto read = [&](const Token *p, Data &data) noexcept {
            if (!p) { trace.safe = false; return false; }
            trace.put(p->name);
            ++trace.fields;
            if (p->name == 'B' && fault == Fault::Field) return false;
            data = p->values;
            if (p->name == 'B' && fault == Fault::Infinite)
                data.bounds.halfY = std::numeric_limits<float>::infinity();
            return true;
        };
        const auto verify = [&](const Ticket &ticket, uint32_t count) noexcept {
            trace.put('!');
            ++trace.verifies;
            if (!table.isBusy() || count != dense.size() || ticket.tableId != I::id(table) ||
                ticket.structureVersion != version || ticket.batch != batch + 1 ||
                !table.readRows(ticket, 0, 0, nullptr)) {
                trace.safe = false;
                return false;
            }
            for (uint32_t r = 0; r < count; ++r) {
                const unsigned i = static_cast<unsigned>(dense[r] - 'A');
                Row row{}, byHandle{};
                if (i >= tokens.size() || !table.readRows(ticket, r, 1, &row) ||
                    !table.readHandle(ticket, history[i], byHandle) ||
                    !matches(row, &tokens[i], gold[i]) || !matches(byHandle, &tokens[i], gold[i])) {
                    trace.safe = false;
                    return false;
                }
                ++trace.checkedRows;
            }
            Row extra{};
            if (table.readRows(ticket, count, 1, &extra)) trace.safe = false;
            return trace.safe && fault != Fault::Verify;
        };
        const bool ok = prep.sample(table, arg.tableId, View{arg.owners, trace}, arg.keys, arg.kinds,
                                    reuse, read, verify, metrics);
        const Delta got{metrics.requests - before.requests, metrics.batches - before.batches,
                        metrics.inspected - before.inspected, metrics.changed - before.changed,
                        metrics.bytes - before.bytes, I::batch(table) - batch};
        const std::string actual(trace.log.data(), trace.used);
        std::cout << "sample group=" << group << " step=" << label << " old=" << order() << " reuse=" << reuse
                  << " result=" << expected << '/' << ok << " expectedTrace=" << want << " actualTrace=" << actual
                  << " expected=";
        print(delta);
        std::cout << " actual=";
        print(got);
        std::cout << " version=" << version << " batch=" << I::batch(table) << " fields=" << trace.fields
                  << " verify=" << trace.verifies << " checkedRows=" << trace.checkedRows << " safe=" << trace.safe << '\n';
        CHECK(ok == expected && trace.safe && delta == got);
        CHECK(trace.fields == delta[2] && trace.verifies == delta[5]);
        CHECK(trace.checkedRows == delta[5] * dense.size());
        CHECK(I::version(table) == version && table.isBusy() == busy);
        if (!busy) {
            for (auto b : {batch, batch + 1}) {
                const Ticket expired{I::id(table), version, b};
                CHECK(!table.readRows(expired, 0, 0, nullptr) && !table.endRead(expired));
            }
        }
        if (want != actual) {
            std::size_t i = 0;
            while (i < want.size() && i < actual.size() && actual[i] == want[i]) ++i;
            std::cerr << "FAIL first-difference step=" << label << " event=" << i;
            if (intentional && i == 7) std::cerr << " field=oldPosition row=1 owner=D";
            std::cerr << " expected=" << (i < want.size() ? want[i] : '-') << " actual="
                      << (i < actual.size() ? actual[i] : '-') << '\n';
            if (intentional) throw Isolated{};
            throw Failure{};
        }
        ++samples;
        denied += !ok;
        published += trace.verifies;
        verified += trace.checkedRows;
    }
    void full(const std::string &label, bool reuse, const std::string &dense, const std::string &trace,
              uint64_t changed = 0, uint64_t bytes = 0) {
        sample(label, in, reuse, true, dense, trace, {1, 1, dense.size(), changed, bytes, 1});
    }
    void skip(const std::string &label) { sample(label, in, true, true, "", "", INVALID); }
    void bad(const std::string &label, const Columns &broken, const std::string &trace, bool pre = false) {
        sample(label, broken, false, false, "", trace, pre ? BEFORE : INVALID);
    }
};

void mapping() {
    Group g;
    World f(g, 1, "AXBCD");
    CHECK(f.key('A').slot == 0 && f.key('B').slot == 1 && f.key('C').slot == 2 && f.key('D').slot == 3);
    const H b = f.key('B'), d = f.key('D');
    CHECK(b.generation == 1 && d.generation == 1);
    f.full("initial", false, "ABCD", "012340A2B3C4D!", 4, 132);
    f.remove('B');
    CHECK(f.table.contains(d) && !f.table.contains(b));
    f.full("delete-B", true, "ADC", "01230A3D2C!");
    f.add('E');
    const H e = f.key('E');
    CHECK(e.tableId == b.tableId && e.slot == b.slot && e.generation == 2);
    CHECK(f.table.contains(d) && !f.table.contains(b) && f.table.contains(e));
    f.full("reuse-B-slot", true, "ADCE", "012340A3D2C4E!", 1, 33);
    f.skip("consecutive");
    f.full("unchanged", false, "ADCE", "012340A3D2C4E!");
    const auto v = I::version(f.table);
    f.remove('X');
    f.full("delete-only-X", true, "ADCE", "01230A2D1C3E!");
    f.add('X');
    f.full("append-X", true, "ADCE", "012340A2D1C3E!");
    f.remove('X', false);
    f.add('Z');
    f.full("equal-size-special-change", true, "ADCE", "012340A2D1C3E!");
    CHECK(I::version(f.table) == v);
}

void positions() {
    Group g;
    World f(g, 2, "XAYBZC");
    f.full("three-specials", false, "ABC", "0123451A3B5C!", 3, 99);
    f.remove('A', false);
    f.full("repair-after-static", true, "CB", "012344C2B!");
    auto v = I::version(f.table);
    f.remove('Y');
    f.full("middle-special", true, "CB", "01233C1B!");
    f.remove('X');
    f.full("first-special", true, "CB", "0122C0B!");
    f.remove('Z', false);
    f.full("last-special", true, "CB", "011C0B!");
    CHECK(I::version(f.table) == v);
}

void specials() {
    Group g;
    World f(g, 3);
    f.full("empty", false, "", "!");
    f.skip("empty-reuse");
    CHECK(!f.prep.added(0, K::Excluded, f.ptr('X'), 0));
    CHECK(!f.prep.added(0, K::Unknown, f.ptr('X'), 1));
    CHECK(!f.prep.added(0, K::Revoked, f.ptr('X'), 1));
    CHECK(!f.prep.added(0, K::Static, f.ptr('A'), 1));
    CHECK(!f.prep.added(0, K::Static, nullptr, 0));
    CHECK(!f.prep.added(1, K::Excluded, f.ptr('X'), 1));
    f.add('X');
    f.add('Y');
    f.add('Z');
    f.full("all-special", true, "", "012!");
    const auto old = f.receipt('Z');
    CHECK(old == 3);
    CHECK(!f.prep.added(3, K::Excluded, f.ptr('Q'), old));
    CHECK(!f.prep.added(3, K::Excluded, f.ptr('Q'), old - 1));
    f.full("reject-nonmonotone", true, "", "012!");
    f.remove('Z');
    CHECK(!f.prep.added(2, K::EmptyZero, f.ptr('Z'), old));
    f.add('Z');
    CHECK(f.receipt('Z') > old);
    f.full("special-same-address", true, "", "012!");
    const auto fresh = f.receipt('Z');
    CHECK(!f.prep.revoke(2, K::EmptyZero, f.ptr('Z'), &old));
    CHECK(!f.prep.revoke(2, K::EmptyZero, f.ptr('Y'), &fresh));
    CHECK(!f.prep.revoke(2, K::EmptyNull, f.ptr('Z'), &fresh));
    CHECK(!f.prep.revoke(1, K::EmptyZero, f.ptr('Z'), &fresh));
    CHECK(!f.prep.revoke(2, K::Static, f.ptr('Z'), nullptr));
    CHECK(!f.prep.revoke(2, K::EmptyZero, nullptr, nullptr));
    CHECK(!f.prep.revoke(3, K::EmptyZero, f.ptr('Z'), nullptr));
    f.full("intact-after-reject", true, "", "012!");
    f.remove('Z');
    f.remove('Y', false);
    f.remove('X', false);
    f.full("empty-again", true, "", "!");
    World m(g, 4, "A");
    CHECK(!m.prep.revoke(0, K::Static, m.ptr('A'), &fresh));
    CHECK(!m.prep.revoke(0, K::Excluded, m.ptr('A'), nullptr));
    CHECK(!m.table.eraseIfOwner(m.key('A'), m.ptr('B')));
    m.full("static-owner-guard", false, "A", "00A!", 1, 33);
}

void corruptions() {
    Group g;
    World f(g, 5, "AXBCD"), other(g, 6, "ABCD");
    f.mixed();
    f.full("before-fault", false, "ADCE", "012340A3D2C4E!", 4, 132);
    // Faults are projected into a NEW full attempt. No change to the
    // protected scene or to a supposedly immutable reuse interval.
    const auto reject = [&](const std::string &label, const Columns &broken, const std::string &prefix, bool pre = false) {
        f.bad(label, broken, prefix, pre);
        f.full("recover-" + label, true, "ADCE", "012340A3D2C4E!");
    };
    auto bad = f.in;
    bad.keys[4].generation = 1;
    reject("last-stale-generation", bad, "01234");
    bad = f.in;
    bad.tableId = other.key('A').tableId;
    CHECK(bad.tableId != f.in.tableId);
    reject("foreign-table", bad, "0");
    bad = f.in;
    bad.owners[2] = f.ptr('B');
    reject("wrong-owner", bad, "012");
    bad = f.in;
    bad.owners[2] = nullptr;
    reject("null-owner", bad, "012");
    bad = f.in;
    std::swap(bad.keys[2], bad.keys[3]);
    reject("static-key-swap", bad, "012");
    // For static entries the true table registration pairs remain intact.
    // The protected owner order must not be reconstructed from those pairs.
    bad = f.in;
    std::swap(bad.keys[2], bad.keys[3]);
    std::swap(bad.owners[2], bad.owners[3]);
    CHECK(bad.owners[2] == f.ptr('D') && f.in.owners[2] == f.ptr('C'));
    std::cout << "caller-difference position=2 expected=C actual=D field=owner\n";
    bad = f.in;
    std::swap(bad.keys[1], bad.keys[2]);
    std::swap(bad.kinds[1], bad.kinds[2]);
    reject("registration-pair-swap", bad, "01");
    bad = f.in;
    bad.owners[4] = f.ptr('D');
    bad.keys[4] = bad.keys[3];
    reject("duplicate-D-missing-E", bad, "01234");
    bad = f.in;
    bad.owners.pop_back();
    bad.kinds.pop_back();
    bad.keys.pop_back();
    reject("missing-E", bad, "", true);
    for (const K kind : {K::Unknown, K::Revoked, static_cast<K>(255), K::EmptyNull}) {
        bad = f.in;
        bad.kinds[2] = kind;
        reject("invalid-category-" + std::to_string(static_cast<unsigned>(kind)), bad, "012");
    }
    bad = f.in;
    bad.owners[1] = f.ptr('Y');
    reject("special-owner", bad, "01");
    bad = f.in;
    bad.kinds[1] = K::EmptyZero;
    reject("special-class", bad, "01");
    bad = f.in;
    bad.kinds[1] = K::Static;
    reject("fake-static", bad, "01");
    World s(g, 7, "AXYZB");
    s.full("special-key-control", false, "AB", "012340A4B!", 2, 66);
    for (unsigned i : {1U, 2U, 3U}) {
        for (bool slot : {true, false}) {
            bad = s.in;
            if (slot) bad.keys[i].slot = 0;
            else bad.keys[i].generation = 1;
            const std::string name = std::string(slot ? "raw-slot-" : "raw-generation-") + bad.owners[i]->name;
            s.bad(name, bad, std::string("0123").substr(0, i + 1));
            s.full("repair-" + name, true, "AB", "012340A4B!");
        }
    }
    World a(g, 8, "A");
    const auto old = a.in;
    const auto h = a.key('A');
    a.remove('A');
    a.add('A');
    CHECK(a.key('A').slot == h.slot && a.key('A').generation == h.generation + 1 && !a.table.contains(h));
    a.bad("reattach-old-key", old, "0");
    a.full("reattach-new-key", true, "A", "00A!", 1, 33);
}

void reuse() {
    Group g;
    World a(g, 9, "AB"), b(g, 10, "C");
    a.full("first", false, "AB", "010A1B!", 2, 66);
    a.skip("adjacent");
    a.full("forced", false, "AB", "010A1B!");
    g.interrupt();
    a.full("interrupted", true, "AB", "010A1B!");
    a.skip("before-B");
    b.full("B", false, "C", "00C!", 1, 33);
    b.skip("B-adjacent");
    a.full("back-to-A", true, "AB", "010A1B!");
    // Simulate an authorized input change after ending interval protection.
    g.interrupt();
    a.ptr('A')->values.layer = 411;
    a.gold[0].layer = 411;
    a.full("layer", true, "AB", "010A1B!", 1, 4);
    g.interrupt();
    a.ptr('B')->values.bounds.centerY = 512;
    a.gold[1].bounds.centerY = 512;
    a.full("box", true, "AB", "010A1B!", 1, 24);
    a.skip("stable-again");
    CHECK(a.metrics.requests == 9 && a.metrics.batches == 6 && a.metrics.inspected == 12);
    CHECK(a.metrics.changed == 4 && a.metrics.bytes == 94 && I::batch(a.table) == 6);
    CHECK(b.metrics.requests == 2 && b.metrics.batches == 1 && b.metrics.inspected == 1);
    CHECK(b.metrics.changed == 1 && b.metrics.bytes == 33 && I::batch(b.table) == 1);
    // Two empty projections both use tableId zero, with distinct lifetimes.
    World u(g, 11, "X"), v(g, 12, "Y");
    u.full("zero-U", false, "", "0!");
    v.full("zero-V", true, "", "0!");
    u.full("back-zero-U", true, "", "0!");
}

void invalidate() {
    Group g;
    World f(g, 13, "AB");
    f.full("before-edit", false, "AB", "010A1B!", 2, 66);
    f.remove('B');
    f.add('C');
    f.full("same-length-static", true, "AC", "010A1C!", 1, 33);
    const auto old = f.key('C');
    f.remove('C');
    f.add('C');
    CHECK(!f.table.contains(old));
    f.full("same-address-new-life", true, "AC", "010A1C!", 1, 33);
    f.remove('A', false);
    f.full("revoke", true, "C", "00C!");
    f.skip("before-close");
    f.prep.close();
    f.sample("closed-preparation", f.in, true, false, "", "", BEFORE);
    CHECK(!f.prep.added(0, K::Static, f.ptr('A'), 0));
    CHECK(!f.prep.revoke(0, K::Static, f.ptr('C'), nullptr));
    CHECK(f.table.close() && !f.table.isUsable());
    f.sample("closed-both", f.in, true, false, "", "", BEFORE);
    World h(g, 14, "X");
    h.full("empty-table", false, "", "0!");
    CHECK(h.table.close());
    h.sample("closed-table", h.in, true, false, "", "", BEFORE);
    World next(g, 15, "A");
    next.full("next-life", false, "A", "00A!", 1, 33);
}

void conflicts() {
    Group g;
    World f(g, 16, "AB");
    f.full("baseline", false, "AB", "010A1B!", 2, 66);
    T::Preparation outer;
    CHECK(f.table.beginPrepare(outer));
    CHECK(f.table.prepareRow(outer, 0, f.ptr('A'), f.gold[0]));
    CHECK(f.table.nextOwner(outer) == f.ptr('B'));
    f.sample("outer-prepare", f.in, true, false, "", "", BEFORE);
    CHECK(f.table.nextOwner(outer) == f.ptr('B') && outer.bytesWritten() == 0);
    CHECK(f.table.prepareRow(outer, 1, f.ptr('B'), f.gold[1]));
    auto t = f.table.publishAndRead(outer);
    CHECK(t.batch == 2);
    Row row{};
    CHECK(f.table.readHandle(t, f.key('A'), row) && matches(row, f.ptr('A'), f.gold[0]));
    CHECK(f.table.endRead(t));
    f.full("after-outer", true, "AB", "010A1B!");
    CHECK(f.table.beginPrepare(outer));
    CHECK(f.table.prepareRow(outer, 0, f.ptr('A'), f.gold[0]));
    CHECK(f.table.prepareRow(outer, 1, f.ptr('B'), f.gold[1]));
    t = f.table.publishAndRead(outer);
    CHECK(t.batch == 4);
    f.sample("outer-read", f.in, true, false, "", "", BEFORE);
    CHECK(f.table.readHandle(t, f.key('B'), row) && matches(row, f.ptr('B'), f.gold[1]));
    CHECK(f.table.endRead(t));
    f.full("after-read", true, "AB", "010A1B!");
    for (bool keys : {true, false}) {
        auto shortView = f.in;
        if (keys) shortView.keys.pop_back();
        else shortView.kinds.pop_back();
        f.sample(keys ? "short-keys" : "short-kinds", shortView, true, false, "", "", BEFORE);
        f.full("restore-view", true, "AB", "010A1B!");
    }
    // Temporary storage fault with an in-bounds first row. No invalid
    // column is read, and unwinding always restores the original vector.
    struct ShortLayer {
        std::vector<uint32_t> &live;
        std::vector<uint32_t> saved;
        explicit ShortLayer(T &table) : live(I::layers(table)), saved(live) {
            saved.pop_back();
            saved.swap(live);
        }
        ~ShortLayer() { saved.swap(live); }
    };
    {
        ShortLayer fault(f.table);
        f.bad("short-layer", f.in, "0");
    }
    f.full("restore-column", true, "AB", "010A1B!");
}

void failures() {
    Group g;
    uint64_t lifetime = 17;
    for (auto fault : {Fault::Field, Fault::Infinite}) {
        World f(g, lifetime++, "AB");
        f.sample(fault == Fault::Field ? "field-false" : "nonfinite", f.in, false, false,
                 "", "010A1B", {1, 0, 2, 1, 33, 0}, fault);
        CHECK(I::batch(f.table) == 0 && !f.table.isBusy());
        f.full("retry-from-A", true, "AB", "010A1B!", 1, 33);
        CHECK(I::batch(f.table) == 1);
        f.skip("stable");
        f.sample("fail-after-success", f.in, false, false, "", "010A1B", {1, 0, 2, 0, 0, 0}, fault);
        f.full("after-fail-no-reuse", true, "AB", "010A1B!");
    }
    World v(g, lifetime, "AB");
    v.sample("verify-false", v.in, false, false, "AB", "010A1B!", {1, 0, 2, 2, 66, 1}, Fault::Verify);
    CHECK(v.metrics.batches == 0 && I::batch(v.table) == 1 && !v.table.isBusy());
    v.full("verify-retry", true, "AB", "010A1B!");
    CHECK(v.metrics.batches == 1 && I::batch(v.table) == 2);
    v.sample("verify-fail-again", v.in, false, false, "AB", "010A1B!", {1, 0, 2, 0, 0, 1}, Fault::Verify);
    v.full("verify-must-redo", true, "AB", "010A1B!");
}

using Bytes = std::array<uint64_t, 7>;
void storage(World &f, const char *label, const Bytes &expected) {
    step = label;
    const auto x = f.prep.storage();
    const Bytes actual{x.mapRequired, x.mapCapacity, x.specialBytes, x.specialCapacity,
                       x.peakCapacity, x.specialMoved, x.specialWritten};
    std::cout << "storage step=" << label << " expected=";
    for (auto n : expected) std::cout << n << ',';
    std::cout << " actual=";
    for (auto n : actual) std::cout << n << ',';
    std::cout << '\n';
    CHECK(expected == actual);
}

void accounting() {
    Group g;
    World f(g, 20);
    storage(f, "empty", {0,0,0,0,0,0,0});
    f.add('A');
    storage(f, "A", {4,4,0,0,4,0,0});
    f.add('X');
    storage(f, "AX", {4,4,24,24,28,0,24});
    f.add('Y');
    storage(f, "AXY", {4,4,48,48,76,24,48});
    f.add('B');
    storage(f, "AXYB", {8,8,48,48,76,24,48});
    f.add('Z');
    storage(f, "AXYBZ", {8,8,72,96,152,72,72});
    f.add('C');
    storage(f, "AXYBZC", {12,16,72,96,152,72,72});
    f.full("mixed-storage", false, "ABC", "0123450A3B5C!", 3, 99);
    storage(f, "no-growth-in-sample", {12,16,72,96,152,72,72});
    f.remove('A');
    storage(f, "XYBZC", {8,16,72,96,152,72,84});
    f.remove('Y');
    storage(f, "XBZC", {8,16,48,96,152,96,112});
    f.remove('X');
    storage(f, "BZC", {8,16,24,96,152,120,140});
    f.remove('Z');
    storage(f, "BC", {8,16,0,96,152,120,164});
    f.full("after-removals", true, "CB", "011C0B!");
    f.prep.close();
    storage(f, "closed", {0,0,0,0,152,120,164});
    CHECK(f.table.close() && f.table.capacityBytes() == 0);
    World only(g, 21, "ABC");
    storage(only, "static-only", {12,16,0,0,24,0,0});
    only.prep.close();
    storage(only, "static-closed", {0,0,0,0,24,0,0});
    // Unit-only size checkpoints. No timers, engine, scene or process sampling.
    std::vector<Token> pool(5000);
    std::vector<const Token *> held;
    held.reserve(pool.size());
    World bulk(g, 23);
    for (uint32_t i = 0; i < pool.size(); ++i) {
        held.push_back(&pool[i]);
        CHECK(bulk.prep.added(i, K::Static, held.back(), 0));
        const auto h = bulk.table.insert(held.back());
        CHECK(h.tableId && h.slot == i && h.generation == 1);
        if (i == 3594) storage(bulk, "static3595", {14380,14380,0,0,23964,0,0});
        if (i == 3595) storage(bulk, "static3596", {14384,21572,0,0,35952,0,0});
    }
    storage(bulk, "static5000", {20000,21572,0,0,35952,0,0});
    bulk.prep.close();
    CHECK(bulk.table.close() && bulk.table.capacityBytes() == 0);
    storage(bulk, "bulk-closed", {0,0,0,0,35952,0,0});
    std::cout << "sizeof preparation=" << sizeof(P) << " group=" << sizeof(Group) << " storage=" << sizeof(P::Storage) << '\n';
}

void bridgeBoundaries() {
    Group g;
    World s(g, 40);
    for (char c : {'X', 'Y'}) {
        const auto i = s.in.owners.size();
        s.in.owners.push_back(s.ptr(c));
        CHECK(s.prep.added(i, K::EmptyNull, s.ptr(c), ++s.serial));
        s.in.keys.push_back({});
        s.in.kinds.push_back(K::EmptyNull);
    }
    s.add('A');
    s.full("same-special-control", false, "A", "0122A!", 1, 33);
    auto duplicate = s.in;
    duplicate.owners[1] = s.ptr('X');
    std::cout << "projection old=XYA passed=XXA kinds=EmptyNull,EmptyNull,Static first=1\n";
    s.bad("duplicate-second-special", duplicate, "01");
    s.full("same-special-restored", true, "A", "0122A!");

    World f(g, 41, "AXBCD");
    f.mixed();
    f.full("protected-order", false, "ADCE", "012340A3D2C4E!", 4, 132);
    auto moved = f.in;
    std::swap(moved.keys[2], moved.keys[3]);
    std::swap(moved.kinds[2], moved.kinds[3]);
    auto project = [&](const Columns &v) {
        std::string text;
        for (const auto *token : v.owners) text += token->name;
        std::cout << "projection protected=" << f.order() << " supplied=" << text << " registrations=";
        for (const auto &k : v.keys) std::cout << v.tableId << '/' << k.slot << '/' << k.generation << ',';
        std::cout << '\n';
        return text;
    };
    CHECK(project(moved) == "AXCDE");
    f.bad("only-static-pairs", moved, "012");
    std::swap(moved.owners[2], moved.owners[3]);
    const auto supplied = project(moved);
    CHECK(supplied == "AXDCE");
    f.sample("both-views-swapped", moved, false, true, "ADCE", "012340A2D3C4E!", {1,1,4,0,0,1});
    const std::string protectedList = "AXCDE";
    const auto index = std::mismatch(protectedList.begin(), protectedList.end(), supplied.begin()).first - protectedList.begin();
    CHECK(index == 2 && protectedList[index] == 'C' && supplied[index] == 'D');
    std::cout << "independent-first-difference position=" << index << " expected=C actual=D\n";
    f.full("restore-authority", false, "ADCE", "012340A3D2C4E!");

    World a(g, 42, "AB"), b(g, 43, "C");
    a.full("camera-1", false, "AB", "010A1B!", 2, 66);
    a.skip("camera-2-continuous");
    // The non-target branch of batchFrustumCulling clears its local flag.
    a.full("camera-after-light", false, "AB", "010A1B!");
    g.interrupt();
    a.gold[0].layer = a.ptr('A')->values.layer = 717;
    a.full("camera-layer", true, "AB", "010A1B!", 1, 4);
    g.interrupt();
    a.gold[1].bounds.halfX = a.ptr('B')->values.bounds.halfX = 818;
    a.full("camera-bounds", true, "AB", "010A1B!", 1, 24);
    b.full("camera-other-scene", false, "C", "00C!", 1, 33);
    a.full("camera-return", true, "AB", "010A1B!");
    a.remove('B');
    a.add('D');
    a.full("camera-edit", true, "AD", "010A1D!", 1, 33);
    // Deliberate caller-contract violation, not a supported edit path.
    a.gold[0].layer = a.ptr('A')->values.layer = 919;
    a.skip("caller-omits-interrupt-no-resample");
    g.interrupt();
    a.full("repair-protection", true, "AD", "010A1D!", 1, 4);
}

void run(unsigned number, const char *name, void (*test)()) {
    step = name;
    group = number;
    const auto start = checks, calls = samples, rejects = denied, tickets = published, rows = verified;
    test();
    std::cout << "PASS group=" << number << " name=" << name << " checks=" << checks - start
              << " samples=" << samples - calls << " denied=" << denied - rejects
              << " published=" << published - tickets << " verifiedRows=" << verified - rows << '\n';
}
} // namespace

int main(int argc, char **argv) {
    try {
        if (argc == 2 && std::string(argv[1]) == "--wrong-position") {
            Group g;
            World f(g, 22, "AXBCD");
            f.mixed();
            f.sample("isolated-D", f.in, false, true, "ADCE", "012340A2D2C4E!", {1,1,4,4,132,1}, Fault::None, true);
            return 0;
        }
        if (argc != 1) return 2;
        run(1, "mapping", mapping);
        run(2, "positions", positions);
        run(3, "specials", specials);
        run(4, "corruptions", corruptions);
        run(5, "reuse", reuse);
        run(6, "invalidate", invalidate);
        run(7, "conflicts", conflicts);
        run(8, "failures", failures);
        run(9, "accounting", accounting);
        run(10, "bridge-boundaries", bridgeBoundaries);
        std::cout << "PASS groups=10 checks=" << checks << " samples=" << samples << " denied=" << denied
                  << " published=" << published << " verifiedRows=" << verified << '\n';
        return 0;
    } catch (const Isolated &) {
        return 1;
    } catch (const Failure &) {
        return 2;
    }
}

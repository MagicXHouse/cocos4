// S2-01c. Single-threaded, non-owning inputs. See the independent replay script.
#include "scene/instance-table/InstanceTable.h"
#ifdef CC_INSTANCE_TABLE_TESTS
#include "InstanceTableTestHooks.h"
#endif
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <deque>
#include <iostream>
#include <iterator>
#include <limits>
#include <map>
#include <new>
#include <random>
#include <set>
#include <string>
#include <tuple>
#include <type_traits>
#include <vector>

namespace cc::scene {

// Read-only observer, deliberately isolated from the 01b executable.
struct InstanceTableTest {
    using T = InstanceTable;
    static uint64_t id(const T &t) { return t._tableId; }
    static uint64_t version(const T &t) { return t._structureVersion; }
    static uint64_t batch(const T &t) { return t._batch; }
    static int phase(const T &t) {
        return t._phase == T::Phase::Writable ? 0 : t._phase == T::Phase::Preparing ? 1 : 2;
    }
    static auto sizes(const T &t) {
        return std::array<size_t, 6>{t._rowToSlot.size(), t._owners.size(), t._bounds.size(),
                                     t._layers.size(), t._visFlags.size(), t._states.size()};
    }
    static size_t slots(const T &t) { return t._slots.size(); }
    static auto slot(const T &t, uint32_t i) { return t._slots.at(i); }
    static uint32_t head(const T &t) { return t._freeHead; }
    static uint32_t index(const T &t, uint32_t r) { return t._rowToSlot.at(r); }
    static const void *owner(const T &t, uint32_t r) { return t._owners.at(r); }
    static T::Data data(const T &t, uint32_t r) {
        return {t._bounds.at(r), t._layers.at(r), t._visFlags.at(r), t._states.at(r)};
    }
    static auto allocation(const T &t) {
        const auto info = [](const auto &v) {
            return std::make_pair(reinterpret_cast<uintptr_t>(v.data()), v.capacity());
        };
        return std::array{info(t._slots), info(t._owners), info(t._bounds), info(t._layers),
                          info(t._visFlags), info(t._states), info(t._rowToSlot)};
    }
    // Exact comparison only within one live object. No padding from Data/ReadRow.
    static std::string contents(const T &t) {
        std::string bytes;
        const auto append = [&](const auto &v) {
            const auto n = v.size();
            bytes.append(reinterpret_cast<const char *>(&n), sizeof n);
            if (n) bytes.append(reinterpret_cast<const char *>(v.data()), n * sizeof(v[0]));
        };
        append(t._slots);
        append(t._owners);
        append(t._bounds);
        append(t._layers);
        append(t._visFlags);
        append(t._states);
        append(t._rowToSlot);
        return bytes;
    }
    static auto snapshot(const T &t) {
        return std::make_tuple(id(t), version(t), batch(t), phase(t), head(t), allocation(t), contents(t));
    }
};
} // namespace cc::scene

namespace {
using T = cc::scene::InstanceTable;
using V = cc::scene::InstanceTableTest;
using H = T::Handle;
using D = T::Data;
using Ticket = T::ReadTicket;
using Work = T::Preparation;
using U = uint32_t;
using W = uint64_t;
constexpr U NONE = UINT32_MAX;
constexpr U OBJECTS = 24;
static_assert(!std::is_copy_constructible_v<T> && !std::is_move_constructible_v<T>);
static_assert(!std::is_copy_assignable_v<T> && !std::is_move_assignable_v<T>);
static_assert(!std::is_copy_constructible_v<Work> && !std::is_move_constructible_v<Work>);

std::string group;
U step, seed;
std::deque<std::string> trace;
struct Stats {
    W cases{}, steps{}, audits{}, registered{}, erased{}, middle{}, tail{}, reused{}, retired{};
    W cleared{}, rebuilt{}, closed{}, writes{}, queries{}, published{}, failed{}, conflict{};
    W guards{}, history{}, tickets{}, foreign{}, fields{}, members{}, staleHits{};
} stats;

void note(const std::string &s) {
    if (group.rfind("random-", 0) != 0) ++step;
    if (trace.size() == 14) trace.pop_front();
    trace.push_back(std::to_string(step) + " " + s);
}
[[noreturn]] void fail(const std::string &why, int line) {
    std::cerr << "FAIL case=" << group << " seed=" << seed << " step=" << step
              << " Independent.cpp:" << line << " first=" << why << '\n';
    for (const auto &s : trace) std::cerr << "  " << s << '\n';
    std::exit(1);
}
#define REQUIRE(expr) do { if (!(expr)) fail(#expr, __LINE__); } while (false)
#define CHECKED(expr, reason) do { if (!(expr)) fail(reason, __LINE__); } while (false)
void startCase(const std::string &s) {
    group = s;
    trace.clear();
    step = seed = 0;
    ++stats.cases;
}
void passed() { std::cout << "PASS " << group << '\n'; }
std::string handle(H h) {
    return std::to_string(h.tableId) + "/" + std::to_string(h.slot) + "/" + std::to_string(h.generation);
}
std::string ticket(Ticket k) {
    return std::to_string(k.tableId) + "/" + std::to_string(k.structureVersion) + "/" + std::to_string(k.batch);
}
bool empty(Ticket k) { return !k.batch && !k.tableId && !k.structureVersion; }
auto bounds(D x) {
    auto b = x.bounds;
    return std::array<float, 6>{b.centerX, b.centerY, b.centerZ, b.halfX, b.halfY, b.halfZ};
}
void compare(D actual, D expected, U object) {
    ++stats.fields;
    const auto field = [object](const std::string &name, auto got, auto want) {
        CHECKED(got == want, name + " object=" + std::to_string(object) + " expected=" +
                std::to_string(want) + " actual=" + std::to_string(got));
    };
    field("layer", actual.layer, expected.layer);
    field("visFlags", actual.visFlags, expected.visFlags);
    field("state", actual.state, expected.state);
    for (U i = 0; i < 6; ++i) {
        if (bounds(actual)[i] != bounds(expected)[i])
            field("bounds[" + std::to_string(i) + "]", bounds(actual)[i], bounds(expected)[i]);
    }
}
D pattern(U i) {
    const float f = static_cast<float>(i % 900000U) + 0.25F;
    return {{-f, f + 1, -f - 2, f + 3, f + 4, f + 5}, i, (i * 2654435761U) ^ 0xA50739B1U,
            static_cast<uint8_t>(T::HasBounds | T::HasNode | (i & 9))};
}
D layer(U n) { return {{}, n, 0, T::Enabled | T::HasNode}; }
D filled(D x) { x.state |= T::Initialized; return x; }
W delta(D a, D b) {
    if (!(a.state & T::Initialized)) return 33;
    return 24 * (bounds(a) != bounds(b)) + 4 * (a.layer != b.layer) +
           4 * (a.visFlags != b.visFlags) + (a.state != filled(b).state);
}

// A key is assigned by the driver. Neither a handle nor a dense row identifies an expectation.
struct Key {
    W epoch;
    U object;
    W serial;
    bool operator<(const Key &b) const {
        return std::tie(epoch, object, serial) < std::tie(b.epoch, b.object, b.serial);
    }
};
struct History {
    W nextSerial{}; // Per replay, so standalone seed runs generate the same input values.
    std::map<Key, H> registrations;
    std::vector<H> dead;
    std::vector<Ticket> ended;
};
std::map<std::tuple<W, U, U>, Key> issued;
std::set<W> tableIds;
W nextEpoch{};
using Values = std::map<Key, D>;

struct Scene {
    History &history;
    std::array<int, OBJECTS> owners{};
    alignas(T) std::byte storage[sizeof(T)];
    T *t{};
    W epoch{}, id{}, version{}, batch{};
    U genLimit;
    Values current, last;
    bool readable{};
    Ticket active{};
    std::vector<U> generations, freeList;
    Work work;
    U cursor{};
    W bytes{};
    bool preparing{};

    explicit Scene(History &h, U limit = NONE, W v = 1, W b = 0)
    : history(h), genLimit(limit) { construct(v, b); }
    Scene(const Scene &) = delete;
    ~Scene() { REQUIRE(!t->isBusy()); t->~T(); }

    void identify() {
        epoch = ++nextEpoch;
        id = V::id(*t);
        REQUIRE(id && tableIds.insert(id).second);
        note("epoch=" + std::to_string(epoch) + " table=" + std::to_string(id));
    }
    void construct(W v, W b) {
        t = ::new (static_cast<void *>(storage)) T();
        version = v;
        batch = b;
        identify();
        audit();
    }
    void rebuild() {
        REQUIRE(!preparing && !readable);
        for (const auto &it : current) history.dead.push_back(h(it.first));
        current.clear();
        last.clear();
        generations.clear();
        freeList.clear();
        const auto address = reinterpret_cast<uintptr_t>(t);
        t->~T();
        construct(1, 0);
        REQUIRE(address == reinterpret_cast<uintptr_t>(t));
        ++stats.rebuilt;
    }
    H h(Key k) const { return history.registrations.at(k); }
    const void *owner(U object) const { return &owners.at(object); }
    U size() const { return static_cast<U>(current.size()); }
    Key find(U object) const {
        for (const auto &e : current) if (e.first.object == object) return e.first;
        fail("missing logical object " + std::to_string(object), __LINE__);
    }
    Key route(U row) const {
        const auto p = V::owner(*t, row);
        for (const auto &e : current) if (owner(e.first.object) == p) return e.first;
        fail("unexpected owner at row " + std::to_string(row), __LINE__);
    }
    std::vector<U> chain() const {
        std::vector<U> out;
        std::set<U> unique;
        for (U i = V::head(*t); i != NONE; i = V::slot(*t, i).nextFree) {
            REQUIRE(i < generations.size() && unique.insert(i).second);
            out.push_back(i);
        }
        return out;
    }
    void audit() const {
        ++stats.audits;
        REQUIRE(t->isUsable() == (id != 0) && V::id(*t) == id);
        REQUIRE(V::version(*t) == version && V::batch(*t) == batch);
        REQUIRE(V::phase(*t) == (readable ? 2 : preparing ? 1 : 0));
        REQUIRE(t->isBusy() == (preparing || readable));
        for (auto n : V::sizes(*t)) REQUIRE(n == current.size());
        REQUIRE(V::slots(*t) == generations.size());
        std::multiset<const void *> expected, actual;
        for (const auto &e : current) expected.insert(owner(e.first.object));
        for (U i = 0; i < size(); ++i) actual.insert(V::owner(*t, i));
        CHECKED(actual == expected, "member multiset");
        ++stats.members;
        std::vector<bool> used(generations.size());
        for (U i = 0; i < size(); ++i) {
            const Key k = route(i);
            const H a = h(k);
            REQUIRE(k.epoch == epoch && (!id || a.tableId == id));
            REQUIRE(a.slot < used.size() && !used[a.slot] && a.slot == V::index(*t, i));
            used[a.slot] = true;
            const auto s = V::slot(*t, a.slot);
            REQUIRE(s.row == i && s.nextFree == NONE && s.generation == a.generation);
            REQUIRE(a.generation && t->contains(a) == (id != 0));
            compare(V::data(*t, i), current.at(k), k.object);
        }
        REQUIRE(chain() == freeList);
        for (auto i : freeList) {
            REQUIRE(!used[i] && generations[i] && V::slot(*t, i).row == NONE);
            used[i] = true;
        }
        for (U i = 0; i < generations.size(); ++i) {
            const auto s = V::slot(*t, i);
            REQUIRE(s.generation == generations[i]);
            if (!used[i]) REQUIRE(!s.generation && s.row == NONE && s.nextFree == NONE);
        }
        if (preparing) REQUIRE(work.rowCount() == size() && work.bytesWritten() == bytes);
        if (readable) {
            REQUIRE(last.size() == size());
            std::vector<T::ReadRow> rows(size());
            REQUIRE(t->readRows(active, 0, size(), rows.data()));
            REQUIRE(t->readRows(active, size(), 0, nullptr));
            for (U i = 0; i < size(); ++i) {
                const auto k = route(i);
                REQUIRE(rows[i].owner == owner(k.object));
                compare(rows[i].data, last.at(k), k.object);
            }
        } else {
            REQUIRE(!t->readRows({id, version, batch}, 0, 0, nullptr));
        }
    }
    template<class F>
    void reject(F action, const std::string &reason, bool stale = false) {
        const auto before = V::snapshot(*t);
        const auto count = work.rowCount();
        const auto n = work.bytesWritten();
        ++stats.guards;
        if (action()) {
            if (stale) ++stats.staleHits;
            fail(reason + " expected=rejected actual=accepted v=" + std::to_string(version) +
                 " batch=" + std::to_string(batch), __LINE__);
        }
        CHECKED(before == V::snapshot(*t) && count == work.rowCount() && n == work.bytesWritten(),
                reason + " rejected with side effects");
    }
    void invalid(H a, bool historical = true) {
        if (historical) ++stats.history;
        reject([&]{ return t->contains(a); }, "stale lookup " + handle(a), historical);
        reject([&]{ return t->write(a, pattern(0xBADF00DU)); }, "stale write " + handle(a), historical);
        reject([&]{ return t->erase(a); }, "stale erase " + handle(a), historical);
    }
    void invalidTicket(Ticket k, bool historical = true) {
        if (historical) ++stats.tickets;
        T::ReadRow out{owner(0), pattern(733)};
        reject([&]{ return t->endRead(k); }, "stale end " + ticket(k), historical);
        reject([&]{ return t->readRows(k, 0, 1, &out); }, "stale read " + ticket(k), historical);
        REQUIRE(out.owner == owner(0));
        compare(out.data, pattern(733), 0);
        reject([&]{ return t->readRows(k, 0, 0, nullptr); }, "stale empty read " + ticket(k), historical);
    }
    H add(U object) {
        for (const auto &e : current) REQUIRE(e.first.object != object);
        Key k{epoch, object, ++history.nextSerial};
        const U expected = freeList.empty() ? static_cast<U>(generations.size()) : freeList.front();
        const H a = t->insert(owner(object));
        note("insert obj=" + std::to_string(object) + " serial=" + std::to_string(k.serial) +
             " returned=" + handle(a) + " expectedSlot=" + std::to_string(expected));
        REQUIRE(history.registrations.emplace(k, a).second && current.emplace(k, D{}).second);
        const auto unique = issued.emplace(std::make_tuple(a.tableId, a.slot, a.generation), k);
        CHECKED(unique.second, "duplicate handle " + handle(a) + " priorSerial=" +
                std::to_string(unique.first->second.serial) + " newSerial=" + std::to_string(k.serial) +
                " ledgerSize=" + std::to_string(current.size()));
        REQUIRE(a.tableId == id && a.slot == expected);
        if (freeList.empty()) generations.push_back(1);
        else {
            freeList.erase(freeList.begin());
            ++stats.reused;
        }
        REQUIRE(a.generation == generations.at(expected));
        ++version;
        ++stats.registered;
        audit();
        REQUIRE(V::index(*t, size() - 1) == a.slot);
        return a;
    }
    void write(U object, D value) {
        const auto k = find(object);
        note("point write " + handle(h(k)) + " layer=" + std::to_string(value.layer));
        REQUIRE(t->write(h(k), value));
        current.at(k) = filled(value);
        ++stats.writes;
        audit();
    }
    void retireOrFree(H a) {
        history.dead.push_back(a);
        U &g = generations.at(a.slot);
        if (g == genLimit) {
            g = 0;
            ++stats.retired;
        } else ++g;
    }
    void drop(U object) {
        const auto k = find(object);
        H a = h(k);
        const U position = V::slot(*t, a.slot).row;
        const H previousTail = h(route(size() - 1));
        note("erase obj=" + std::to_string(object) + " " + handle(a) + " row=" +
             std::to_string(position) + " previousTail=" + handle(previousTail));
        REQUIRE(t->erase(a));
        current.erase(k);
        retireOrFree(a);
        if (generations[a.slot]) freeList.insert(freeList.begin(), a.slot);
        ++version;
        ++stats.erased;
        audit();
        // Only a postcondition on the observed positions. The ledger has no row order.
        if (position < size()) {
            REQUIRE(V::index(*t, position) == previousTail.slot);
            ++stats.middle;
        } else ++stats.tail;
        invalid(a);
        invalid({id, a.slot, generations.at(a.slot)}, false);
    }
    void clear() {
        note("clear");
        REQUIRE(t->clear());
        ++version;
        identify();
        std::set<U> released;
        for (const auto &e : current) {
            H a = h(e.first);
            retireOrFree(a);
            if (generations[a.slot]) released.insert(a.slot);
        }
        current.clear();
        // The contract leaves the order of this prefix open. Check its exact set and old suffix.
        auto observed = chain();
        REQUIRE(observed.size() == released.size() + freeList.size());
        auto mid = observed.begin() + released.size();
        REQUIRE(std::set<U>(observed.begin(), mid) == released);
        REQUIRE(std::equal(mid, observed.end(), freeList.begin()));
        freeList = observed;
        ++stats.cleared;
        audit();
    }
    void begin() {
        note("begin rows=" + std::to_string(size()) + " v=" + std::to_string(version) +
             " priorBatch=" + std::to_string(batch));
        REQUIRE(t->beginPrepare(work));
        preparing = true;
        bytes = cursor = 0;
        audit();
        if (!history.ended.empty()) invalidTicket(history.ended.back());
    }
    void submit(D value) {
        const auto k = route(cursor);
        note("row=" + std::to_string(cursor) + " object=" + std::to_string(k.object) +
             " layer=" + std::to_string(value.layer));
        REQUIRE(t->prepareRow(work, cursor, owner(k.object), value));
        bytes += delta(current.at(k), value);
        current.at(k) = filled(value);
        ++cursor;
        audit();
    }
    void fill(U salt = 0) {
        while (cursor < size()) {
            auto k = route(cursor);
            auto d = current.at(k);
            d.state &= ~T::Initialized;
            if (salt) d = pattern(salt + 101U * k.object + static_cast<U>(k.serial));
            submit(d);
        }
    }
    void conflicts() {
        ++stats.conflict;
        Work other;
        reject([&]{ return t->insert(owner(OBJECTS - 1)).tableId != 0; }, "busy insert");
        if (size()) {
            auto a = h(current.begin()->first);
            reject([&]{ return t->erase(a); }, "busy erase");
            reject([&]{ return t->write(a, pattern(98)); }, "busy write");
        }
        reject([&]{ return t->clear(); }, "busy clear");
        reject([&]{ return t->close(); }, "busy close");
        reject([&]{ return t->beginPrepare(other); }, "busy begin");
        reject([&]{ return t->prepareRow(other, 0, owner(0), {}); }, "unbound submit");
        reject([&]{ return t->abortPrepare(other); }, "unbound abort");
        reject([&]{ return !empty(t->publishAndRead(other)); }, "unbound publish");
        audit();
    }
    void publish() {
        REQUIRE(preparing && cursor == size());
        note("publish bytes=" + std::to_string(bytes));
        active = t->publishAndRead(work);
        REQUIRE(active.tableId == id && active.structureVersion == version && active.batch == batch + 1);
        REQUIRE(work.bytesWritten() == bytes);
        ++batch;
        ++stats.published;
        last = current;
        readable = true;
        preparing = false;
        audit();
        if (!history.ended.empty()) invalidTicket(history.ended.back());
        invalidTicket({id, version ^ 1U, batch}, false);
        invalidTicket({id, version, batch ^ 1U}, false);
        T::ReadRow out{};
        reject([&]{ return t->readRows(active, NONE, 1, &out); }, "invalid first");
        reject([&]{ return t->readRows(active, size(), 1, &out); }, "past end");
        reject([&]{ return t->readRows(active, 0, 1, nullptr); }, "null output");
        audit();
    }
    void windows() {
        REQUIRE(readable);
        T::ReadRow guard{owner(OBJECTS - 1), pattern(817)};
        for (U start = 0; start <= size(); ++start) {
            for (U length = 0; length <= size() - start; ++length) {
                std::vector<T::ReadRow> output(length + 2, guard);
                REQUIRE(t->readRows(active, start, length, output.data() + 1));
                for (U edge : {0U, length + 1}) {
                    REQUIRE(output[edge].owner == guard.owner);
                    compare(output[edge].data, guard.data, OBJECTS - 1);
                }
                for (U j = 0; j < length; ++j) {
                    auto key = route(start + j);
                    REQUIRE(output[j + 1].owner == owner(key.object));
                    compare(output[j + 1].data, last.at(key), key.object);
                }
            }
        }
    }
    void end() {
        note("end " + ticket(active));
        REQUIRE(readable && t->endRead(active));
        history.ended.push_back(active);
        readable = false;
        invalidTicket(active);
        audit();
    }
    void aborted() {
        preparing = false;
        ++stats.failed;
        REQUIRE(work.bytesWritten() == bytes);
        const auto unexpected = t->publishAndRead(work);
        CHECKED(empty(unexpected), "publication after failure ticket=" + ticket(unexpected));
        audit();
        invalidTicket({id, version, batch}, false);
        invalidTicket({id, version, batch + 1}, false);
        reject([&]{ return t->prepareRow(work, cursor, owner(0), {}); }, "expired prepare");
        reject([&]{ return t->abortPrepare(work); }, "double abort");
    }
    void abort() {
        note("explicit abort cursor=" + std::to_string(cursor));
        REQUIRE(t->abortPrepare(work));
        aborted();
    }
    void early() {
        REQUIRE(cursor < size());
        note("early publish cursor=" + std::to_string(cursor) + "/" + std::to_string(size()));
        auto k = t->publishAndRead(work);
        CHECKED(empty(k), "incomplete publication expected=none actual=" + ticket(k));
        aborted();
    }
    void badRow(U row, U object, D value) {
        note("bad row=" + std::to_string(row) + " object=" + std::to_string(object));
        REQUIRE(!t->prepareRow(work, row, owner(object), value));
        aborted();
    }
    void cycle(U salt = 0) {
        begin();
        fill(salt);
        publish();
        end();
    }
    void stopped() {
        id = 0;
        audit();
        for (const auto &e : current) invalid(h(e.first));
        reject([&]{ return t->insert(owner(OBJECTS - 1)).tableId != 0; }, "stopped insert");
        reject([&]{ return t->clear(); }, "stopped clear");
        reject([&]{ return t->beginPrepare(work); }, "stopped begin");
        reject([&]{ return !empty(t->publishAndRead(work)); }, "stopped publish");
        reject([&]{ return t->prepareRow(work, 0, owner(0), {}); }, "stopped submit");
        reject([&]{ return t->abortPrepare(work); }, "stopped abort");
        if (!history.ended.empty()) invalidTicket(history.ended.back());
    }
    void close() {
        note("close twice");
        for (const auto &e : current) history.dead.push_back(h(e.first));
        REQUIRE(t->close());
        current.clear();
        freeList.clear();
        generations.clear();
        stopped();
        for (auto a : V::allocation(*t)) REQUIRE(a.second == 0);
        const auto before = V::snapshot(*t);
        REQUIRE(t->close() && before == V::snapshot(*t));
        if (!history.dead.empty()) invalid(history.dead.back());
        ++stats.closed;
    }
};

#ifndef CC_INSTANCE_TABLE_TESTS
std::array<U, 2> readPair(Scene &s, U a, U b, U oldA, U oldB, bool canRead, W expectedBytes) {
    REQUIRE(s.current.at(s.find(0)).layer == a && s.current.at(s.find(1)).layer == b);
    REQUIRE(s.last.at(s.find(0)).layer == oldA && s.last.at(s.find(1)).layer == oldB);
    REQUIRE(s.work.bytesWritten() == expectedBytes && s.readable == canRead);
    const U x = V::data(*s.t, 0).layer;
    const U y = V::data(*s.t, 1).layer;
    REQUIRE(x == a && y == b);
    T::ReadRow out[2]{};
    bool ok = s.t->readRows(s.active, 0, 2, out);
    REQUIRE(ok == canRead);
    if (ok) REQUIRE(out[0].data.layer == a && out[1].data.layer == b);
    else {
        REQUIRE(!s.t->readRows({s.id, s.version, s.batch + 1}, 0, 2, out));
        REQUIRE(!out[0].owner && !out[1].owner);
    }
    std::cout << "  stored=(" << x << ',' << y << ") lastSuccess=(" << oldA << ',' << oldB
              << ") readable=" << ok << " bytes=" << s.work.bytesWritten() << " batch=" << s.batch;
    if (ok) std::cout << " read=(" << out[0].data.layer << ',' << out[1].data.layer << ')';
    std::cout << '\n';
    return {out[0].data.layer, out[1].data.layer};
}

void retry() {
    startCase("retry-66-4-0");
    History history;
    Scene s(history);
    s.add(0);
    s.add(1);
    s.begin();
    s.submit(layer(1));
    s.submit(layer(2));
    s.publish();
    auto first = readPair(s, 1, 2, 1, 2, true, 66);
    s.end();
    s.begin();
    s.submit(layer(3));
    s.abort();
    readPair(s, 3, 2, 1, 2, false, 4);
    s.begin();
    s.submit(layer(3));
    s.submit(layer(2));
    s.publish();
    auto retryValue = readPair(s, 3, 2, 3, 2, true, 0);
    REQUIRE(first != retryValue);
    s.end();
    passed();

    startCase("all-filled-abort-and-point-write");
    s.begin();
    s.submit(layer(11));
    s.submit(layer(12));
    s.conflicts();
    s.abort();
    readPair(s, 11, 12, 3, 2, false, 8);
    s.write(1, layer(13));
    s.begin();
    s.submit(layer(11));
    s.submit(layer(13));
    s.publish();
    readPair(s, 11, 13, 11, 13, true, 0);
    s.end();
    passed();
}

#endif

// Short, separately selectable witnesses. Every one also runs on the unmodified table.
void witness(const std::string &name) {
    startCase(name);
    History history;
    Scene s(history);
    if (name == "duplicate") {
        s.add(0);
        s.add(1);
    } else if (name == "generation") {
        auto old = s.add(0);
        s.drop(0);
        s.add(0);
        s.invalid(old);
    } else if (name == "column") {
        s.add(0);
        s.add(1);
        s.write(1, pattern(37));
        s.drop(0);
    } else if (name == "old-end") {
        s.cycle();
        s.cycle();
        REQUIRE(s.batch == 2);
    } else if (name == "partial") {
        s.add(0);
        s.add(1);
        s.begin();
        s.submit(layer(6));
        s.early();
    } else if (name == "after-abort") {
        s.add(0);
        s.add(1);
        s.begin();
        s.submit(layer(6));
        s.abort();
    } else fail("unknown witness", __LINE__);
    passed();
}

#ifndef CC_INSTANCE_TABLE_TESTS
void directed() {
    History history;
    startCase("C03-and-free-slot-probes");
    Scene c(history);
    c.add(0);
    H removed = c.add(1);
    c.drop(1);
    H d = c.add(3);
    REQUIRE(d.slot == 1 && d.generation == 2);
    c.invalid(removed);
    c.add(4);
    c.drop(3);
    REQUIRE(c.route(0).object == 0 && c.route(1).object == 4);
    REQUIRE(V::index(*c.t, 0) == 0 && V::index(*c.t, 1) == 2);
    c.invalid(removed);
    c.invalid(d);
    c.close();
    passed();

    startCase("single-column-deltas-and-range-reads");
    Scene slices(history);
    for (U i = 0; i < 10; ++i) slices.add(i);
    slices.cycle(24);
    slices.drop(4);
    slices.add(4);
    slices.cycle(52);
    const auto previous = slices.active;
    for (U field = 0; field < 9; ++field) {
        slices.begin();
        for (U row = 0; row < slices.size(); ++row) {
            D value = slices.current.at(slices.route(row));
            value.state &= ~T::Initialized;
            if (row == 4) {
                auto &box = value.bounds;
                std::array<float *, 6> coord{&box.centerX, &box.centerY, &box.centerZ,
                                             &box.halfX, &box.halfY, &box.halfZ};
                if (field < 6) *coord[field] += 1;
                if (field == 6) value.layer ^= 0x80000000U;
                if (field == 7) value.visFlags ^= 0xFFFFFFFFU;
                if (field == 8) value.state ^= T::Enabled;
            }
            slices.submit(value);
        }
        REQUIRE(slices.bytes == (field < 6 ? 24U : field < 8 ? 4U : 1U));
        slices.abort();
        slices.begin();
        slices.fill();
        REQUIRE(slices.bytes == 0);
        slices.publish();
        slices.invalidTicket(previous);
        slices.windows();
        slices.end();
    }
    std::cout << "  abortBytes=24,24,24,24,24,24,4,4,1 retryBytes=0 validWindows=594\n";
    passed();

    startCase("failed-batch-middle-same-owner-reuse");
    Scene s(history);
    for (U i = 0; i < 5; ++i) s.add(i);
    s.cycle(400);
    s.begin();
    s.submit(pattern(88));
    s.submit(pattern(89));
    s.badRow(2, 3, pattern(77));
    auto old = s.h(s.find(1));
    s.drop(1);
    REQUIRE(s.route(1).object == 4);
    auto fresh = s.add(1);
    REQUIRE(old.slot == fresh.slot && fresh.generation == old.generation + 1 && old.tableId == fresh.tableId);
    s.invalid(old);
    s.cycle(600);
    for (U i = 0; i < 32; ++i) {
        s.drop(1);
        auto next = s.add(1);
        REQUIRE(next.slot == old.slot && next.generation == fresh.generation + i + 1);
        s.write(1, pattern(11));
        s.invalid(old);
        s.invalid(fresh);
    }
    s.drop(2);
    s.drop(3);
    s.add(5);
    s.add(6);
    s.cycle();
    passed();

    startCase("consecutive-clear-and-placement-new");
    s.clear();
    s.clear();
    s.add(0);
    s.cycle(111);
    s.rebuild();
    auto a = s.add(0);
    s.cycle(555);
    auto k = history.ended.back();
    s.rebuild();
    auto b = s.add(0);
    REQUIRE(a.slot == b.slot && a.generation == b.generation && a.tableId != b.tableId);
    s.begin();
    s.fill(555);
    s.publish();
    REQUIRE(k.structureVersion == s.active.structureVersion && k.batch == s.active.batch);
    s.invalidTicket(k);
    for (auto oldTicket : history.ended) s.invalidTicket(oldTicket);
    s.audit();
    s.end();
    for (auto past : history.dead) s.invalid(past);
    s.invalid({0, b.slot, b.generation}, false);
    s.invalid({b.tableId, b.slot, 0}, false);
    s.invalid({b.tableId, NONE, b.generation}, false);
    s.invalid({b.tableId, b.slot + 1, b.generation}, false);
    s.invalid({b.tableId, b.slot, b.generation + 1}, false);
    s.audit();
    passed();

    startCase("two-active-tables-and-busy");
    Scene r(history);
    r.add(0);
    s.rebuild();
    s.add(0);
    s.invalid(r.h(r.find(0)), false);
    r.invalid(s.h(s.find(0)), false);
    stats.foreign += 2;
    s.begin();
    r.reject([&]{ return r.t->beginPrepare(s.work); }, "work already bound");
    r.begin();
    s.reject([&]{ return s.t->prepareRow(r.work, 0, s.owner(0), {}); }, "foreign work");
    r.reject([&]{ return r.t->abortPrepare(s.work); }, "foreign abort");
    r.reject([&]{ return !empty(r.t->publishAndRead(s.work)); }, "foreign publish");
    s.conflicts();
    r.conflicts();
    s.submit(layer(7));
    r.submit(layer(5));
    r.publish();
    s.publish();
    REQUIRE(r.batch == s.batch && r.version == s.version);
    s.invalidTicket(r.active, false);
    r.invalidTicket(s.active, false);
    s.conflicts();
    r.conflicts();
    r.end();
    s.end();
    r.close();
    s.close();
    passed();

    startCase("invalid-input-and-retry");
    s.rebuild();
    s.add(0);
    s.add(1);
    s.cycle(81);
    for (U pos = 0; pos < 6; ++pos) {
        for (float f : {std::numeric_limits<float>::quiet_NaN(),
                        std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()}) {
            s.begin();
            s.submit(pattern(pos + 200));
            D d = pattern(57);
            auto &box = d.bounds;
            std::array<float *, 6> coord{&box.centerX, &box.centerY, &box.centerZ,
                                         &box.halfX, &box.halfY, &box.halfZ};
            *coord[pos] = f;
            s.badRow(1, 1, d);
            s.cycle(910 + pos);
        }
    }
    s.begin();
    s.badRow(1, 1, layer(12));
    s.begin();
    s.submit(layer(1));
    s.badRow(0, 0, layer(22));
    s.begin();
    s.fill();
    s.badRow(2, 0, {});
    s.cycle(79);
    passed();
}

#endif

void randomRun(U randomSeed, U count, U limit) {
    startCase("random-" + std::to_string(randomSeed));
    seed = randomSeed;
    std::mt19937 rng(seed);
    auto choose = [&](U n) -> U { REQUIRE(n); return rng() % n; };
    History history;
    Scene left(history, limit), right(history, limit);
    const auto before = stats;
    std::array<U, 16> kinds{};
    for (step = 1; step <= count; ++step) {
        ++stats.steps;
        const bool useLeft = choose(2) != 0;
        Scene &s = useLeft ? left : right;
        Scene &other = useLeft ? right : left;
        U roll = choose(100);
        U op = roll < 28 ? 0 : roll < 43 ? 1 : roll < 56 ? 2 : roll < 64 ? 3 :
               roll < 72 ? 4 : roll < 78 ? 5 : roll < 82 ? 6 : roll < 86 ? 7 :
               roll < 90 ? 8 : roll < 92 ? 9 : roll < 94 ? 10 : roll < 96 ? 11 :
               roll == 96 ? 12 : roll == 97 ? 13 : roll == 98 ? 14 : 15;
        if (op == 0 && s.size() == OBJECTS - 1) op = 1;
        if (!s.size() && (op == 1 || op == 2 || op == 3 || op == 5 || op == 6 || op == 7)) op = 0;
        ++kinds[op];
        note(std::string(useLeft ? "L" : "R") + " op=" + std::to_string(op) +
             " epoch=" + std::to_string(s.epoch) + " n=" + std::to_string(s.size()));
        const auto pick = [&](const Scene &table) {
            auto it = table.current.begin();
            std::advance(it, choose(table.size()));
            return it->first;
        };
        switch (op) {
            case 0: {
                std::set<U> live;
                for (const auto &e : s.current) live.insert(e.first.object);
                U o = choose(OBJECTS - 1);
                while (live.count(o)) o = (o + 1) % (OBJECTS - 1);
                s.add(o);
                break;
            }
            case 1: s.drop(pick(s).object); break;
            case 2: {
                auto key = pick(s);
                D d = pattern(rng());
                if (choose(2)) {
                    d = s.current.at(key);
                    d.state &= ~T::Initialized;
                    switch (choose(5)) {
                        case 0: d.visFlags ^= 0x80000001U; break;
                        case 1: d.bounds.halfZ += 1; break;
                        case 2: d.layer ^= 0x7FFFU; break;
                        case 3: d.state ^= T::CastShadow; break;
                    }
                }
                s.write(key.object, d);
                break;
            }
            case 3: {
                auto a = s.h(pick(s));
                REQUIRE(s.t->contains(a));
                ++stats.queries;
                a.generation = 0;
                s.invalid(a, false);
                break;
            }
            case 4: s.cycle(choose(2) ? rng() : 0); break;
            case 5:
            case 6:
            case 7: {
                s.begin();
                U n = choose(s.size() + (op == 5));
                for (U i = 0; i < n; ++i) s.submit(pattern(rng()));
                if (op == 5) s.abort();
                if (op == 6) s.early();
                if (op == 7) s.badRow(n, OBJECTS - 1, pattern(rng()));
                if (choose(2)) s.cycle(choose(2) ? rng() : 0);
                break;
            }
            case 8:
                if (other.size()) {
                    s.invalid(other.h(pick(other)), false);
                    ++stats.foreign;
                }
                other.begin();
                s.begin();
                s.reject([&]{ return s.t->abortPrepare(other.work); }, "cross abort");
                other.fill();
                other.publish();
                s.fill();
                s.publish();
                s.invalidTicket(other.active, false);
                other.invalidTicket(s.active, false);
                other.end();
                s.end();
                break;
            case 9: s.clear(); break;
            case 10:
                s.begin();
                s.conflicts();
                s.fill(rng());
                s.conflicts();
                s.publish();
                s.conflicts();
                s.end();
                break;
            case 11:
                if (s.size()) {
                    auto k = pick(s);
                    H a = s.h(k);
                    s.drop(k.object);
                    s.add(k.object);
                    s.invalid(a);
                } else s.cycle();
                break;
            case 12: s.close(); s.rebuild(); break;
            case 13: s.rebuild(); break;
            case 14: s.clear(); s.clear(); break;
            case 15:
                s.begin();
                s.fill();
                s.publish();
                if (!history.ended.empty()) s.invalidTicket(history.ended[choose(static_cast<U>(history.ended.size()))]);
                s.end();
                break;
        }
        // Probe an old registration and ticket on BOTH live receivers at every possible step.
        if (!history.dead.empty()) {
            auto a = history.dead[choose(static_cast<U>(history.dead.size()))];
            left.invalid(a);
            right.invalid(a);
        }
        if (!history.ended.empty()) {
            auto k = history.ended[choose(static_cast<U>(history.ended.size()))];
            left.invalidTicket(k);
            right.invalidTicket(k);
        }
        left.audit();
        right.audit();
    }
    step = count;
    left.close();
    right.close();
    left.rebuild();
    right.rebuild();
    left.add(0);
    right.add(0);
    for (const auto &entry : history.registrations) {
        if (entry.first.epoch == left.epoch || entry.first.epoch == right.epoch) continue;
        left.invalid(entry.second);
        right.invalid(entry.second);
    }
    left.begin();
    right.begin();
    left.fill(800);
    right.fill(801);
    left.publish();
    right.publish();
    for (auto k : history.ended) {
        left.invalidTicket(k);
        right.invalidTicket(k);
    }
    left.end();
    right.end();
    std::cout << "  seed=" << seed << " steps=" << count << " genLimit=" << limit
              << " ops[0..15]=";
    for (auto n : kinds) std::cout << n << ',';
    std::cout << " mid=" << stats.middle - before.middle << " tail=" << stats.tail - before.tail
              << " reuse=" << stats.reused - before.reused << " retire=" << stats.retired - before.retired
              << " publish=" << stats.published - before.published << " abort=" << stats.failed - before.failed
              << " staleHandleSets=" << stats.history - before.history
              << " staleTicketSets=" << stats.tickets - before.tickets << '\n';
    passed();
}

#ifdef CC_INSTANCE_TABLE_TESTS
namespace hooks = cc::scene::instanceTableTest;
void growthFailure(Scene &s, int point) {
    const auto initial = V::allocation(*s.t);
    const auto content = V::contents(*s.t);
    hooks::reservesBeforeFailure = point;
    note("reserve failure after " + std::to_string(point));
    auto failed = s.t->insert(s.owner(2));
    hooks::reservesBeforeFailure = -1;
    REQUIRE(failed.tableId == 0 && content == V::contents(*s.t));
    const auto after = V::allocation(*s.t);
    int moved = 0;
    for (size_t i = 0; i < initial.size(); ++i) moved += initial[i].first != after[i].first;
    REQUIRE((moved > 0) == (point > 0));
    if (moved) ++s.version;
    s.audit();
    std::cout << "  reservesBeforeFailure=" << point << " moved=" << moved
              << " versionAfter=" << s.version << '\n';
}

void limits() {
    History history;
    startCase("generation-retirement-and-limits");
    hooks::maxGeneration = 3;
    hooks::maxSlots = 5;
    Scene m(history, 3);
    for (U i = 0; i < 5; ++i) m.add(i);
    m.cycle(478);
    for (U obj : {4U, 1U}) {
        for (U n = 0; n < 2; ++n) {
            m.drop(obj);
            m.add(obj);
        }
    }
    m.drop(4);
    m.drop(0);
    m.drop(3);
    hooks::maxRows = m.size();
    m.reject([&]{ return m.t->insert(m.owner(5)).tableId != 0; }, "row limit with free slots");
    hooks::maxRows = NONE;
    m.clear();
    m.clear();
    REQUIRE((m.generations == std::vector<U>{2, 0, 2, 2, 0}));
    for (U i = 0; i < 3; ++i) m.add(i);
    m.reject([&]{ return m.t->insert(m.owner(3)).tableId != 0; }, "slot limit");
    m.cycle(99);
    for (H a : history.dead) m.invalid(a);
    m.close();
    hooks::maxSlots = NONE;
    hooks::maxGeneration = NONE;
    passed();

    // Enumerate the full vectors for this build, without prescribing reserve order.
    for (int clearFirst : {0, 1}) {
        for (int point = 0; point < 7; ++point) {
            startCase(std::string(clearFirst ? "growth-clear-" : "growth-retry-") + std::to_string(point));
            Scene s(history);
            auto old = s.add(0);
            s.cycle(512);
            growthFailure(s, point);
            if (clearFirst) {
                s.clear();
                s.clear();
                s.add(0);
                s.invalid(old);
            }
            s.add(2);
            s.cycle(514);
            s.close();
            passed();
        }
    }
    for (U mode = 0; mode < 4; ++mode) {
        startCase("structure-limit-" + std::to_string(mode));
        hooks::initialVersion = UINT64_MAX - (mode == 3 ? 2 : 1);
        Scene s(history, NONE, hooks::initialVersion);
        hooks::initialVersion = 1;
        H a = s.add(0);
        if (mode == 3) growthFailure(s, 2);
        REQUIRE(s.version == UINT64_MAX);
        s.write(0, pattern(17));
        hooks::maxRows = 1;
        s.reject([&]{ return s.t->insert(s.owner(1)).tableId != 0; }, "capacity before exhaustion");
        hooks::maxRows = NONE;
        s.begin();
        s.conflicts();
        s.fill();
        s.publish();
        s.conflicts();
        s.end();
        const auto before = V::contents(*s.t);
        const auto alloc = V::allocation(*s.t);
        if (mode == 0) REQUIRE(!s.t->erase(a));
        if (mode == 1) REQUIRE(!s.t->clear());
        if (mode >= 2) REQUIRE(!s.t->insert(s.owner(1)).tableId);
        s.stopped();
        REQUIRE(before == V::contents(*s.t) && alloc == V::allocation(*s.t));
        s.close();
        passed();
    }

    startCase("batch-limit");
    hooks::initialBatch = UINT64_MAX - 1;
    Scene b(history, NONE, 1, hooks::initialBatch);
    hooks::initialBatch = 0;
    b.add(0);
    b.begin();
    b.fill(33);
    b.abort();
    b.begin();
    b.fill();
    b.publish();
    REQUIRE(b.active.batch == UINT64_MAX);
    b.conflicts();
    b.end();
    const auto contents = V::contents(*b.t);
    REQUIRE(!b.t->beginPrepare(b.work));
    b.stopped();
    REQUIRE(V::contents(*b.t) == contents);
    b.close();
    passed();

    startCase("id-limit-last-in-process");
    Scene survivor(history);
    survivor.add(0);
    hooks::lastIdFloor = UINT64_MAX - 2;
    Scene finalTable(history);
    REQUIRE(finalTable.id == UINT64_MAX - 1);
    H past = finalTable.add(0);
    finalTable.clear();
    REQUIRE(finalTable.id == UINT64_MAX);
    finalTable.add(0);
    finalTable.invalid(past);
    T exhausted;
    Work work;
    REQUIRE(!exhausted.isUsable() && !exhausted.beginPrepare(work) && !exhausted.clear());
    REQUIRE(!exhausted.insert(survivor.owner(1)).tableId && exhausted.close() && exhausted.close());
    finalTable.cycle(446);
    const auto old = V::contents(*finalTable.t);
    REQUIRE(!finalTable.t->clear());
    finalTable.stopped();
    REQUIRE(old == V::contents(*finalTable.t));
    finalTable.close();
    survivor.cycle(872);
    survivor.drop(0);
    survivor.close();
    passed();
}
#endif

void summary() {
    std::cout << "PASS cases=" << stats.cases << " randomSteps=" << stats.steps
              << " audits=" << stats.audits << " registrations=" << stats.registered
              << " erases=" << stats.erased << " nonTail=" << stats.middle << " tail=" << stats.tail
              << " reuse=" << stats.reused << " retired=" << stats.retired << " clear=" << stats.cleared
              << " rebuilt=" << stats.rebuilt << " doubleClose=" << stats.closed
              << " pointWrites=" << stats.writes << " queries=" << stats.queries
              << " publications=" << stats.published << " failedAttempts=" << stats.failed
              << " busyGroups=" << stats.conflict << " crossHandleSets=" << stats.foreign << '\n'
              << "PASS rejectionChecks=" << stats.guards << " historicalHandleTriples=" << stats.history
              << " historicalTicketTriples=" << stats.tickets << " historicalHits=" << stats.staleHits
              << " memberComparisons=" << stats.members << " dataComparisons=" << stats.fields
              << " memberDiff=0 dataDiff=0 (fail-fast)\n";
}
} // namespace

int runIndependentChecks(int argc, char **argv) {
    if (argc == 2) witness(argv[1]);
    else if (argc == 3) {
        U limit = NONE;
#ifdef CC_INSTANCE_TABLE_TESTS
        limit = hooks::maxGeneration = 3;
#endif
        randomRun(static_cast<U>(std::stoul(argv[1])), static_cast<U>(std::stoul(argv[2])), limit);
    } else if (argc == 1) {
#ifdef CC_INSTANCE_TABLE_TESTS
        hooks::maxGeneration = 3;
        randomRun(20261217, 12000, 3);
        hooks::maxGeneration = NONE;
        limits();
#else
        for (auto name : {"duplicate", "generation", "column", "old-end", "partial", "after-abort"}) witness(name);
        retry();
        directed();
        for (U randomSeed : {12345U, 20261217U, 314159265U, 4294967295U})
            randomRun(randomSeed, 15000, NONE);
#endif
    } else return 2;
    summary();
    return 0;
}

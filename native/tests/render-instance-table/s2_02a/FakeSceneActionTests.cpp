#include "FakeSceneAction.h"

#include <cstdlib>
#include <iostream>
#include <string_view>

namespace action {
Text branch, step;
void mark(const Text &name) { step = name; }

[[noreturn]] void fail(const Text &field, const Text &expected, const Text &actual) {
    std::cerr << "FAIL " << branch << " step=" << step << " field=" << field
              << " expected=[" << expected << "] actual=[" << actual << "]\n";
    std::exit(EXIT_FAILURE);
}

template <class T, class U>
void eq(const Text &field, const T &expected, const U &actual) {
    if (!(expected == actual)) {
        std::ostringstream a, b;
        a << expected;
        b << actual;
        fail(field, a.str(), b.str());
    }
}
} // namespace action

namespace fake {
void require(bool ok, const char *want, const char *got) {
    if (!ok) action::fail("guard", want, got);
}
} // namespace fake

namespace cc::scene {
// Only invoked on open storage. Return value data, never references to rows.
struct InstanceTableTest {
    static uint64_t inspect(const InstanceTable &t, const std::vector<fake::Locator> &positions,
                            const std::vector<fake::Kind> &classes, uint64_t id,
                            const fake::Legacy &old, const std::string &expected,
                            const std::vector<InstanceTable::Handle> &issued) {
        using namespace action;
        eq("usable", true, t.isUsable());
        eq("positions", expected.size(), positions.size());
        eq("classes", expected.size(), classes.size());
        eq("members", expected.size(), old.models.size());
        size_t rows = 0;
        for (size_t i = 0; i < expected.size(); ++i) {
            const auto p = positions.at(i);
            const char e = expected[i];
            if (e >= '1' && e <= '9') {
                const Handle h{id, p.slot, p.generation};
                eq("live H", full(issued.at(e - '1')), full(h));
                eq("target", true, classes[i] == Kind::Target);
                eq("resolves", true, t.contains(h));
                const auto row = t._slots.at(h.slot).row;
                eq("reverse", h.slot, t._rowToSlot.at(row));
                eq("owner", static_cast<const void *>(old.models.at(i)), t._owners.at(row));
                ++rows;
            } else {
                eq("no slot", UINT32_MAX, p.slot);
                eq("no generation", 0U, p.generation);
                const auto kind = e == 'Z' ? Kind::EmptyZero : e == 'P' ? Kind::Target : Kind::EmptyNull;
                eq("non-live classification", true, classes[i] == kind);
            }
        }
        eq("row count", rows, t._owners.size());
        return t._structureVersion;
    }
};
} // namespace cc::scene

namespace {
using namespace action;
using Observer = cc::scene::InstanceTableTest;

// Independent event fragments, not assembled from a call's returned state.
const Text FIRST = "protect expireBuild initialize built ";
const Text REBUILD = "protect earlyErase RevokedAwaitRemoval expireBuild destroy initialize built ";
const Text FROM_NULL = "protect oldNull RevokedAwaitRemoval expireBuild destroy initialize built ";
const Text GET = "get got ";
const Text REMOVE = "MRremove find checkRemove sameRelation consume lodCleanup detach 07-A:present erase ";
const Text ADD = "attach append 07+A:absent branchDone ";
const Text ADD_B = "attach append 07+B:absent branchDone ";
const Text COMMIT = "candidate commit ";
const Text RETURN = "finally tail returned confirmed ";
const Text ABORT = "STOP/exception cancelAction rethrow ";
const Text CLEAR = "unregister detach 07-A:present destroy clear ";

struct Expected {
    unsigned adds, removes, revoked, created, consumed, cancelled, candidates, commits, confirmed, invalid, live;
    unsigned empty, early, searches, finds, getters, finals;
    const char *cause;
};

struct Fault {
    const int *identity;
};

struct Trial {
    Mesh q{2, 3, false}, zero{0, 0, true};
    Machine m;
    Site s{'S', 1};
    std::unique_ptr<Site> t;
    Actor a{{'A', Source::Ordinary, nullptr, Build::NotBuilt, 0, &s.base.old}, 11, 1};
    Actor b{{'B', Source::Ordinary, nullptr, Build::NotBuilt, 0, &s.base.old}, 22, 2};
    std::vector<Handle> book;
    size_t cursor{0};
    unsigned caught{0}, stale{0};

    explicit Trial(const char *name) {
        branch = name;
        mark("empty fixture");
        std::cout << "\nBEGIN " << name << '\n';
    }

    Text nm(Actor &actor, Site &site) {
        const auto label = [&](const Legacy *v) {
            if (!v) return '-';
            if (v == &site.old()) return site.name;
            fail("receiver", "current scene or null", "different lifetime");
        };
        return Text{label(actor.model.destination), label(actor.model.scene)};
    }

    // Seal physical identities against the logical number and slot/generation
    // in the script, including the two independent first slots of S and T.
    void issued(char role, unsigned number, uint32_t slot, uint32_t generation, bool freshTable = false) {
        mark("seal H" + std::to_string(number));
        const auto h = m.last;
        eq("next H", number, book.size() + 1);
        eq("candidate number", number, m.count.candidates);
        eq("slot", slot, h.slot);
        eq("generation", generation, h.generation);
        eq("valid table", true, h.tableId != 0);
        for (const auto prior : book) {
            eq("table lifetime", freshTable, prior.tableId != h.tableId);
            eq("unique full handle", false, same(prior, h));
        }
        book.push_back(h);
        std::cout << "  H" << number << "=" << full(h) << " owner=" << role << '\n';
    }

    uint64_t inspect(Site &site, const Text &positions) {
        return m.observe(site, [&](const Table &table, const auto &loc, const auto &kinds, uint64_t id) {
            return Observer::inspect(table, loc, kinds, id, site.old(), positions, book);
        });
    }

    // A dash for positions means the gate MUST be closed. No sealed observer.
    void state(const Text &at, Site &site, Actor &who, const Text &list, const Text &relation,
               const Text &positions, uint64_t version, unsigned op, unsigned build, bool waiting) {
        mark(at);
        const auto &c = m.count;
        const auto old = site.list();
        const auto actual = nm(who, site);
        eq("old order", list, old);
        eq("N/M", relation, actual);
        eq("active O", op, m.operation());
        eq("L", who.model.role == 'A' ? 1U : 2U, who.lease);
        eq("B", build, who.build);
        eq("pending", waiting, m.waiting().has_value());
        eq("stopped", positions == "-", m.stopped);
        eq("post-stop touches", 0U, m.postStopTouches());
        eq("post-stop admission reads", 0U, m.postStopReads());
        eq("illegal access", 0U, c.illegal);
        eq("conservation", c.candidates, c.revoked + c.invalidated + c.live);
        if (m.stopped) {
            eq("closed public entry", false, m.available(site, m.last));
        } else {
            eq("version", version, inspect(site, positions));
            for (size_t i = 0; i < book.size(); ++i) {
                const char h = static_cast<char>('1' + i);
                eq(Text("availability H") + h, positions.find(h) != Text::npos, m.available(site, book[i]));
            }
        }
        std::cout << branch << " step=" << at << " site=" << site.name << '#' << site.old().lifetime
                  << " list=[" << old << "] N/M=" << actual << " actor=" << who.model.role
                  << " O/L/B=" << op << '/' << who.lease << '/' << build << " lastO=" << m.lastSerial()
                  << " enabled=" << who.enabled << " node/segments/evidence=" << who.nodeRef << '/' << who.model.builtSegments << '/' << who.evidence
                  << " pos=[" << positions << "] v=" << (m.stopped ? "closed" : std::to_string(version))
                  << " old(+/-)=" << c.adds << '/' << c.removes << " MR/getter/other=" << c.mr << '/' << c.callback
                  << '/' << c.other << " get=" << c.getters << " pending(+/use/cancel)=" << c.created << '/'
                  << c.consumed << '/' << c.cancelled << " early/revoke=" << c.earlyRevoked << '/' << c.revoked
                  << " candidate/commit/confirm/void/live=" << c.candidates << '/' << c.commits << '/'
                  << c.successes << '/' << c.invalidated << '/' << c.live << " empty=" << c.empty
                  << " cause=" << (m.stopped ? m.first : "-") << " postStop=" << m.postStopTouches()
                  << '/' << m.postStopReads() << " exceptions=" << c.exceptions << '\n';
    }

    void events(const Text &expected) {
        mark("event sequence");
        const auto actual = m.trace.substr(cursor);
        std::cout << "  events=[" << actual << "]\n";
        eq("original and adapter events", expected, actual);
        cursor = m.trace.size();
    }

    void seed(bool target) {
        mark("setup +A");
        m.seed(s, a, target ? &q : nullptr);
        if (target) issued('A', 1, 0, 1);
        state("setup", s, a, "A", "SS", target ? "1" : "N", target ? 2 : 1, 0, 1, false);
        eq("initial evidence", true, a.evidence);
        eq("initial result", true, a.model.proof == (target ? Build::Completed : Build::TrustedNull));
        events(ADD + (target ? "insert commit " : "commit "));
    }

    // Shared manual prefix: the old member remains in S, the old slot is
    // already invalid, and not one new registration exists during the build.
    Hooks rebuilding(unsigned op, unsigned oldBuild, unsigned newBuild, unsigned oldH, uint64_t version,
                     const Mesh *input) {
        mark("save original build");
        const unsigned savedBuild = a.build;
        const unsigned priorRemoves = m.count.removes;
        const unsigned priorConsumed = m.count.consumed;
        eq("original build", oldBuild, savedBuild);
        Hooks hooks;
        hooks.getter = [this]() -> Site & { return s; };
        hooks.observe = [=](const Text &at) {
            if (at == "removed" || at == "added") return;
            const bool entry = at == "destroy-entry";
            const bool ready = at == "ready";
            if (ready) {
                mark("ready before remove");
                eq("pending retained", true, m.waiting().has_value());
                std::cout << "  BUILD " << branch << " L=" << a.lease << " savedB=" << savedBuild
                          << " pendingOldB=" << m.waiting()->build << " newB=" << a.build
                          << " result=" << (input ? (input->segments ? "Q" : "zero") : "null") << '\n';
                eq("pending original build", savedBuild, m.waiting()->build);
                eq("new completed build", newBuild, a.build);
                eq("fresh build", true, a.build != savedBuild);
                eq("remove not yet called", priorRemoves, m.count.removes);
                eq("not yet consumed", priorConsumed, m.count.consumed);
                eq("result proof", true, a.model.proof == (input ? Build::Completed : Build::TrustedNull));
            }
            state(at, s, a, "A", "SS", oldH ? "P" : "N", version, op, ready ? newBuild : oldBuild, true);
            const auto &r = *m.waiting();
            eq("pending O", op, r.action);
            eq("pending component", 11U, r.component);
            eq("pending L", 1U, r.lease);
            eq("pending B", oldBuild, r.build);
            eq("pending S lifetime", 1U, r.life);
            eq("pending A", &a.model, r.object);
            eq("pending reason", true, r.reason == (oldH ? Kind::Target : Kind::EmptyNull));
            eq("pending h", full(oldH ? book.at(oldH - 1) : Handle{}), full(r.h));
            eq("new candidate forbidden", oldH, m.count.candidates);
            eq("early revocations", oldH, m.count.earlyRevoked);
            eq("node reference", at != "destroyed", a.nodeRef);
            eq("evidence validity", ready, a.evidence);
            const Mesh *physical = ready ? input : entry && oldH ? &q : nullptr;
            eq("mesh", physical, a.model.mesh);
            eq("segments", physical ? physical->segments : 0U, a.model.builtSegments);
        };
        return hooks;
    }

    void follow(Hooks &hooks, std::function<void(const Text &)> check) {
        const auto prefix = hooks.observe;
        hooks.observe = [prefix, check](const Text &at) {
            if (prefix) prefix(at);
            check(at);
        };
    }

    Notice first(Actor &actor, Site &site, unsigned op, unsigned build, unsigned h, bool newSite = false) {
        mark("first attachment");
        Hooks hooks;
        hooks.getter = [&]() -> Site & { return site; };
        const Text role(1, actor.model.role);
        const Text attached(2, site.name);
        hooks.observe = [&](const Text &at) {
            if (at == "added") {
                issued(actor.model.role, h, 0, 1, newSite);
                state(at, site, actor, role, attached, std::to_string(h), 2, op, build, false);
                eq("waiting for outer return", true, m.unconfirmed());
            } else {
                state(at, site, actor, "", Text(1, site.name) + "-", "", 1, op, at == "ready" ? build : 0, false);
                eq("node restored", true, actor.nodeRef);
            }
        };
        const auto n = m.assign(actor, nullptr, &q, hooks);
        state("returned", site, actor, role, attached, std::to_string(h), 2, 0, build, false);
        events(FIRST + GET + (actor.model.role == 'A' ? ADD : ADD_B) + COMMIT + RETURN);
        eq("completed", true, n.status() == Status::Completed);
        return n;
    }

    // A stale delivery cannot change the current permit, any identity or any
    // business counter. The open-table observation surrounds, never enters, replay.
    void staleNotice(const Notice &n, Status status, Site &site, const Text &pos, uint64_t version) {
        mark("replay sealed O" + std::to_string(n.id()));
        eq("record state", true, n.status() == status);
        const auto stamp = [&] {
            const auto &c = m.count;
            std::ostringstream out;
            out << m.operation() << '/' << m.lastSerial() << '/' << m.unconfirmed() << '/' << m.first
                << '/' << m.trace << '/' << site.old().events << '/' << site.list() << '/' << full(m.last)
                << '/' << c.adds << '/' << c.removes << '/' << c.created << '/' << c.consumed
                << '/' << c.cancelled << '/' << c.candidates << '/' << c.commits << '/' << c.successes
                << '/' << c.invalidated << '/' << c.live << '/' << c.revoked << '/' << c.empty
                << '/' << c.touches << '/' << c.reads << '/' << c.getters << '/' << c.finally
                << '/' << c.checks << '/' << c.matched << '/' << c.refused << '/' << c.exceptions
                << '/' << c.unregistered << '/' << c.earlySearch << '/' << c.originalFind;
            if (m.waiting()) {
                const auto &p = *m.waiting();
                out << '/' << p.action << '/' << p.component << '/' << p.lease << '/' << p.build
                    << '/' << p.object << '/' << p.life << '/' << static_cast<int>(p.reason) << '/' << full(p.h);
            }
            return out.str();
        };
        if (!m.stopped) eq("version before", version, inspect(site, pos));
        const auto before = stamp();
        eq("Stale", true, m.replay(n) == Reply::Stale);
        eq("no effect", before, stamp());
        if (!m.stopped) eq("version after", version, inspect(site, pos));
        ++stale;
        std::cout << "  Stale O" << n.id() << (status == Status::Completed ? " completed" : " cancelled")
                  << " during O" << m.operation() << " pending=" << bool(m.waiting())
                  << " submitted=" << m.unconfirmed() << " oldCalls=0 unchanged\n";
    }

    void finish(const Expected &e) {
        mark("branch totals");
        const auto &c = m.count;
        eq("old adds", e.adds, c.adds);
        eq("old removes", e.removes, c.removes);
        eq("revoked", e.revoked, c.revoked);
        eq("pending made", e.created, c.created);
        eq("pending used", e.consumed, c.consumed);
        eq("pending cancelled", e.cancelled, c.cancelled);
        eq("candidates", e.candidates, c.candidates);
        eq("commits", e.commits, c.commits);
        eq("outer success", e.confirmed, c.successes);
        eq("invalidated", e.invalid, c.invalidated);
        eq("live", e.live, c.live);
        eq("empty positions", e.empty, c.empty);
        eq("early revoked", e.early, c.earlyRevoked);
        eq("early searches", e.searches, c.earlySearch);
        eq("early comparisons", e.searches, c.earlyCompared);
        eq("original finds", e.finds, c.originalFind);
        eq("original comparisons", e.finds, c.originalCompared);
        eq("getter calls", e.getters, c.getters);
        eq("finally calls", e.finals, c.finally);
        eq("first cause", e.cause, m.first);
        eq("global stop", *e.cause != 0, m.stopped);
        eq("no action left", 0U, m.operation());
        eq("no pending left", false, bool(m.waiting()));
        eq("exceptions propagated", caught, c.exceptions);
        eq("no unexamined events", cursor, m.trace.size());
        eq("post-stop table", 0U, m.postStopTouches());
        eq("post-stop admission", 0U, m.postStopReads());
        eq("illegal accesses", 0U, c.illegal);
        eq("unknown is not stale", true, m.replay(Notice{}) == Reply::Unproven);
        std::cout << "PASS " << branch << " old=" << c.adds << '/' << c.removes
                  << " earlyLookup=" << c.earlySearch << '/' << c.earlyCompared
                  << " find=" << c.originalFind << '/' << c.originalCompared
                  << " early/totalRevoked=" << c.earlyRevoked << '/' << c.revoked
                  << " pending=" << c.created << '/' << c.consumed << '/' << c.cancelled
                  << " candidate/commit/confirm/void/live=" << c.candidates << '/' << c.commits << '/'
                  << c.successes << '/' << c.invalidated << '/' << c.live << " empty=" << c.empty
                  << " checks/matched/refused=" << c.checks << '/' << c.matched << '/' << c.refused
                  << " stale=" << stale << " thrown=" << caught << " cause=" << (m.stopped ? m.first : "-")
                  << " postStop=" << m.postStopTouches() << '/' << m.postStopReads() << '\n';
    }
};

// Common prefix and the normal MR route, used also for immutable old-receipt replays.
Notice rebind(Trial &r, unsigned op, unsigned oldBuild, unsigned oldH, uint64_t v,
              const Mesh *input, unsigned nextBuild, const Text &position, const Notice *prior = nullptr,
              Hooks::ReturnPath returnPath = Hooks::ReturnPath::Normal) {
    auto hooks = r.rebuilding(op, oldBuild, nextBuild, oldH, v, input);
    hooks.returnPath = returnPath;
    const bool target = position != "N" && position != "Z";
    const auto nextVersion = target ? v + 1 : v;
    const unsigned priorSuccess = r.m.count.successes;
    const unsigned priorConsumed = r.m.count.consumed;
    r.follow(hooks, [&](const Text &at) {
        if (at == "ready" && prior) r.staleNotice(*prior, Status::Completed, r.s, "P", v);
        if (at == "removed") {
            r.state(at, r.s, r.a, "", "S-", "", v, op, nextBuild, false);
            eq("consumed once at remove", priorConsumed + 1, r.m.count.consumed);
        }
        if (at == "added") {
            if (target) r.issued('A', oldH + 1, 0, oldH + 1);
            r.state(at, r.s, r.a, "A", "SS", position, nextVersion, op, nextBuild, false);
            eq("submitted only", true, r.m.unconfirmed());
            eq("no early success", priorSuccess, r.m.count.successes);
            if (prior) r.staleNotice(*prior, Status::Completed, r.s, position, nextVersion);
        }
    });
    mark("assign controlled mesh");
    const auto n = r.m.assign(r.a, &r.s, input, hooks);
    const bool loss = returnPath == Hooks::ReturnPath::DropProof;
    const Text commit = target ? COMMIT : position == "N" ? "commitNull " : "commitZero ";
    r.events((oldH ? REBUILD : FROM_NULL) + GET + REMOVE + ADD + commit +
             (loss ? "finally tail returned STOP/finishProof cancelAction " : RETURN));
    r.state("after-return", r.s, r.a, "A", "SS", loss ? "-" : position, nextVersion, 0, nextBuild, false);
    eq("no second consumption", priorConsumed + 1, r.m.count.consumed);
    eq("receipt", true, n.status() == (loss ? Status::Cancelled : Status::Completed));
    return n;
}

void group1() {
    {
        Trial r("G1a");
        r.seed(false);
        rebind(r, 1, 1, 0, 1, &r.q, 2, "1");
        const unsigned firstQ = r.a.build;
        rebind(r, 2, 2, 1, 3, &r.q, 3, "2");
        const unsigned secondQ = r.a.build;
        eq("same Q rebuilt", true, firstQ != secondQ);
        for (bool on : {false, true}) {
            mark("toggle model enabled");
            r.a.enabled = on;
            r.state(on ? "model-on" : "model-off", r.s, r.a, "A", "SS", "2", 4, 0, 3, false);
            eq("model enabled", on, r.a.enabled);
        }
        r.events("");
        r.m.disable(r.s, r.a);
        r.state("disabled", r.s, r.a, "", "S-", "", 5, 0, 3, false);
        eq("disable retained B", secondQ, r.a.build);
        r.events("find lodCleanup revoke invalidate detach 07-A:present erase shift ");
        Hooks hooks;
        hooks.getter = [&]() -> Site & { return r.s; };
        hooks.observe = [&](const Text &at) {
            if (at == "ready") {
                r.state(at, r.s, r.a, "", "S-", "", 5, 3, 3, false);
                eq("same Q", &r.q, r.a.model.mesh);
            } else {
                r.issued('A', 3, 0, 3);
                r.state(at, r.s, r.a, "A", "SS", "3", 6, 3, 3, false);
            }
        };
        mark("enable");
        const Notice n = r.m.enable(r.a, hooks);
        eq("enable retained B", secondQ, r.a.build);
        std::cout << "  REUSE G1a L=" << r.a.lease << " firstQ=" << firstQ << " secondQ=" << secondQ
                  << " afterEnable=" << r.a.build << '\n';
        r.events("protect reuseBuild " + GET + ADD + COMMIT + RETURN);
        r.staleNotice(n, Status::Completed, r.s, "3", 6);
        for (size_t i : {0U, 1U}) {
            mark("replay H" + std::to_string(i + 1));
            eq("old joint request", false, r.m.replayHandle(r.s, r.book[i], r.a));
        }
        r.state("H1-H2-rejected", r.s, r.a, "A", "SS", "3", 6, 0, 3, false);
        eq("rebuild count", 2U, r.m.count.built);
        eq("destroy count", 2U, r.m.count.destroyed);
        eq("initialize count", 2U, r.m.count.initialized);
        r.finish({4,3, 2,2,2,0, 3,3,3,0,1, 1,1,2,3,3,3,""});
    }
    for (bool zero : {false, true}) {
        Trial r(zero ? "G1c" : "G1b");
        r.seed(false);
        rebind(r, 1, 1, 0, 1, zero ? &r.zero : nullptr, 2, zero ? "Z" : "N");
        r.finish({2,1, 0,1,1,0, 0,0,1,0,0, 2,0,1,1,1,1,""});
    }
}

void group2() {
    for (unsigned route = 0; route < 3; ++route) {
        Trial r(route == 0 ? "G2a" : route == 1 ? "G2b" : "G2c");
        r.seed(true);
        auto hooks = r.rebuilding(1, 1, 2, 1, 3, &r.q);
        if (route == 1) {
            hooks.getter = [&]() -> Site & {
                r.m.getterRemove(r.s, r.a);
                r.state("getter-removed", r.s, r.a, "", "S-", "-", 0, 0, 2, false);
                return r.s;
            };
        }
        if (route == 2) hooks.route = Hooks::Route::Forward;
        r.follow(hooks, [&](const Text &at) {
            if (at == "ready") {
                std::cout << "  common O1 component=11 A L1 B2 S#1 oldH1=" << full(r.book.front())
                          << " pending=1 next=get then remove\n";
            }
            if (at == "removed") {
                mark("after remove authorization");
                eq("matched original relation", 1U, r.m.count.matched);
                eq("pending consumption", route == 0 ? 1U : 0U, r.m.count.consumed);
                r.state(at, r.s, r.a, "", "S-", route == 0 ? "" : "-", 3, route == 0 ? 1 : 0, 2, false);
            }
            if (at == "added") {
                if (route == 0) r.issued('A', 2, 0, 2);
                r.state(at, r.s, r.a, "A", "SS", route == 0 ? "2" : "-", 4, route == 0 ? 1 : 0, 2, false);
            }
        });
        mark("G2 setter");
        r.m.assign(r.a, &r.s, &r.q, hooks);
        const auto &c = r.m.count;
        eq("MR count", route == 0 ? 1U : 0U, c.mr);
        eq("getter count", route == 1 ? 1U : 0U, c.callback);
        eq("other count", route == 2 ? 1U : 0U, c.other);
        eq("reached pending authority", route == 1 ? 0U : 1U, c.checks);
        eq("rejected issuer", route == 2 ? 1U : 0U, c.refused);
        if (route == 0) {
            r.events(REBUILD + GET + REMOVE + ADD + COMMIT + RETURN);
            r.finish({2,1, 1,1,1,0, 2,2,1,0,1, 0,1,1,1,1,1,""});
        } else {
            const Text interrupted = route == 1 ?
                "get STOP/getterRemove cancelAction cancelPending callbackRemove find lodCleanup detach 07-A:present erase got " :
                "get got otherRemove find checkRemove sameRelation refuseOrigin STOP/origin cancelAction cancelPending lodCleanup detach 07-A:present erase ";
            r.events(REBUILD + interrupted + ADD + "finally tail returned ");
            r.finish({2,1, 1,1,0,1, 1,1,0,0,0, 0,1,1,1,1,1,route == 1 ? "getterRemove" : "origin"});
        }
    }
}

void group3() {
    {
        Trial r("G3a");
        r.seed(true);
        rebind(r, 1, 1, 1, 3, &r.q, 2, "2");
        Hooks hooks;
        hooks.getter = [&]() -> Site & { return r.s; };
        hooks.observe = [&](const Text &at) {
            if (at == "added") {
                r.issued('B', 3, 1, 1);
                r.state(at, r.s, r.b, "AB", "SS", "23", 5, 2, 3, false);
            } else {
                r.state(at, r.s, r.b, "A", "S-", "2", 4, 2, at == "ready" ? 3 : 0, false);
            }
        };
        mark("independent +B");
        r.m.assign(r.b, nullptr, &r.q, hooks);
        r.state("B-returned", r.s, r.b, "AB", "SS", "23", 5, 0, 3, false);
        r.events(FIRST + GET + ADD_B + COMMIT + RETURN);
        r.finish({3,1, 1,1,1,0, 3,3,2,0,2, 0,1,1,1,2,2,""});
    }
    {
        Trial r("G3b");
        r.seed(true);
        // Independent B already has trusted geometry when it enters the callback.
        r.b.model.mesh = &r.q;
        r.b.model.proof = Build::Completed;
        r.b.model.builtSegments = 2;
        r.b.nodeRef = r.b.evidence = true;
        r.b.build = 3;
        auto hooks = r.rebuilding(1, 1, 2, 1, 3, &r.q);
        hooks.afterBuild = [&] {
            r.m.unrelatedAdd(r.s, r.b);
            r.state("interleaved-B", r.s, r.b, "AB", "SS", "-", 0, 0, 3, false);
        };
        r.follow(hooks, [&](const Text &at) {
            if (at == "removed") r.state(at, r.s, r.a, "B", "S-", "-", 0, 0, 2, false);
            if (at == "added") r.state(at, r.s, r.a, "BA", "SS", "-", 0, 0, 2, false);
        });
        mark("interleaved setter");
        r.m.assign(r.a, &r.s, &r.q, hooks);
        r.events(REBUILD + "STOP/interleavedAdd cancelAction cancelPending " + ADD_B + GET +
                 "MRremove find lodCleanup detach 07-A:present erase " + ADD + "finally tail returned ");
        eq("B still attached", "SS", r.nm(r.b, r.s));
        r.finish({3,1, 1,1,0,1, 1,1,0,0,0, 0,1,1,1,1,1,"interleavedAdd"});
    }
    for (unsigned variant = 0; variant < 3; ++variant) {
        Trial r(variant == 0 ? "G3c" : variant == 1 ? "G3d" : "G3e");
        const bool initial = variant == 2;
        const bool gap = variant == 0;
        if (!initial) r.seed(true);
        auto hooks = initial ? Hooks{} : r.rebuilding(1, 1, 2, 1, 3, &r.q);
        hooks.getter = [&]() -> Site & { return r.s; };
        const unsigned build = initial ? 1 : 2;
        r.follow(hooks, [&](const Text &at) {
            if (initial && at != "added") {
                r.state(at, r.s, r.a, "", "S-", "", 1, 1, at == "ready" ? 1 : 0, false);
            }
            if (at == "removed") r.state(at, r.s, r.a, "", "S-", "", 3, 1, 2, false);
            if (at == "added") {
                r.issued('A', build, 0, build);
                r.state(at, r.s, r.a, "A", "SS", std::to_string(build), initial ? 2 : 4, 1, build, false);
            }
        });
        int marker = 0;
        const auto raise = [&] {
            mark(gap ? "throw between remove and add" : "throw during setter tail");
            eq("committed before throw", !gap, r.m.unconfirmed());
            eq("no premature confirmation", 0U, r.m.count.successes);
            eq("finally before tail only", gap ? 0U : 1U, r.m.count.finally);
            ++marker;
            throw Fault{&marker};
        };
        if (gap) hooks.afterRemove = raise;
        else hooks.tail = raise;
        mark("exceptional setter");
        try {
            r.m.assign(r.a, initial ? nullptr : &r.s, &r.q, hooks);
            fail("exception", "original fault", "swallowed");
        } catch (const Fault &fault) {
            mark("outer caller caught exception");
            eq("exception identity", &marker, fault.identity);
            ++r.caught;
        } catch (...) {
            fail("exception type", "Fault", "replacement");
        }
        eq("one throw", 1, marker);
        eq("one catch", 1U, r.caught);
        std::cout << "  exception=" << (gap ? "before-add" : "setter-tail") << " identity=preserved caught=1\n";
        r.state("exception", r.s, r.a, gap ? "" : "A", gap ? "S-" : "SS", "-", 0, 0, build, false);
        r.events((initial ? FIRST : REBUILD) + GET + (initial ? "" : REMOVE) +
                 (gap ? "STOP/exception cancelAction finally rethrow " : ADD + COMMIT + "finally tail " + ABORT));
        if (gap) r.finish({1,1, 1,1,1,0, 1,1,0,0,0, 0,1,1,1,1,1,"exception"});
        else if (!initial) r.finish({2,1, 1,1,1,0, 2,2,0,1,0, 0,1,1,1,1,1,"exception"});
        else r.finish({1,0, 0,0,0,0, 1,1,0,1,0, 0,0,0,0,1,1,"exception"});
    }
}

void group4() {
    for (bool missing : {false, true}) {
        Trial r(missing ? "G4b" : "G4a");
        const auto old = r.first(r.a, r.s, 1, 1, 1);
        const auto next = rebind(r, 2, 1, 1, 3, &r.q, 2, "2", missing ? nullptr : &old,
                                 missing ? Hooks::ReturnPath::DropProof : Hooks::ReturnPath::Normal);
        if (missing) {
            eq("not stale", 0U, r.stale);
            r.finish({2,1, 1,1,1,0, 2,2,1,1,0, 0,1,1,1,2,2,"finishProof"});
        } else {
            r.staleNotice(next, Status::Completed, r.s, "2", 4);
            eq("old O1 twice and old O2 once", 3U, r.stale);
            r.finish({2,1, 1,1,1,0, 2,2,2,0,1, 0,1,1,1,2,2,""});
        }
    }
}

void group5() {
    {
        Trial r("G5a");
        const auto n = r.first(r.a, r.s, 1, 1, 1);
        mark("clean S destruction");
        r.m.destroySite(r.s, r.a);
        r.a.model.destination = nullptr;
        r.events(CLEAR);
        eq("one unregister", 1U, r.m.count.unregistered);
        eq("no global stop", false, r.m.stopped);
        eq("A detached", true, r.a.model.scene == nullptr);
        mark("new T");
        r.t = std::make_unique<Site>('T', 2);
        r.b.model.destination = &r.t->old();
        r.first(r.b, *r.t, 2, 2, 2, true);
        r.staleNotice(n, Status::Completed, *r.t, "2", 2);
        r.state("T-unchanged", *r.t, r.b, "B", "TT", "2", 2, 0, 2, false);
        r.finish({2,0, 0,0,0,0, 2,2,2,1,1, 0,0,0,0,2,2,""});
    }
    {
        Trial r("G5b");
        r.seed(true);
        r.t = std::make_unique<Site>('T', 2);
        auto hooks = r.rebuilding(1, 1, 2, 1, 3, &r.q);
        hooks.getter = [&]() -> Site & {
            mark("interrupt O1 and destroy S");
            eq("associated", 1U, r.m.operation());
            eq("pending before destruction", true, bool(r.m.waiting()));
            r.m.destroySite(r.s, r.a);
            r.a.model.destination = &r.t->old();
            r.state("S-gone", *r.t, r.a, "", "T-", "-", 0, 0, 2, false);
            eq("geometry gone", false, r.a.nodeRef);
            return *r.t;
        };
        r.follow(hooks, [&](const Text &at) {
            if (at == "added") r.state("legacy-T-add", *r.t, r.a, "A", "TT", "-", 0, 0, 2, false);
        });
        mark("interrupted setter");
        const auto cancelled = r.m.assign(r.a, &r.s, &r.q, hooks);
        r.events(REBUILD + "get interrupted STOP/sceneDestroyed cancelAction cancelPending " + CLEAR +
                 "got " + ADD + "finally tail returned ");
        r.staleNotice(cancelled, Status::Cancelled, *r.t, "-", 0);
        eq("one unregister", 1U, r.m.count.unregistered);
        eq("still no geometry", false, r.a.evidence);
        eq("no legacy repair", 0U, r.a.model.builtSegments);
        r.finish({2,0, 1,1,0,1, 1,1,0,0,0, 0,1,1,0,1,1,"sceneDestroyed"});
    }
}

// Independent replay of the reviewer's eight completions in one lease.
// N and Z describe outcomes, digits are logical Hs. B is independent of both.
void buildHistory() {
    Trial r("BuildHistory");
    r.seed(false);
    struct Transition {
        unsigned priorB, nextB;
        const Mesh *input;
        char oldPosition, newPosition;
        uint64_t readyVersion, finalVersion;
    };
    const Transition script[] = {
        {1, 2, nullptr, 'N', 'N', 1, 1},
        {2, 3, nullptr, 'N', 'N', 1, 1},
        {3, 4, &r.zero, 'N', 'Z', 1, 1},
        {4, 5, &r.zero, 'Z', 'Z', 1, 1},
        {5, 6, &r.q, 'Z', '1', 1, 2},
        {6, 7, &r.q, '1', '2', 3, 4},
        {7, 8, nullptr, '2', 'N', 5, 5},
    };
    const Text fromZero = "protect oldZero RevokedAwaitRemoval expireBuild destroy initialize built ";
    std::vector<unsigned> history{r.a.build};
    std::cout << "  HISTORY initial L=" << r.a.lease << " B=" << r.a.build << " result=null position=N\n";
    unsigned op = 0;
    for (const auto &item : script) {
        ++op;
        mark("history before rebuild " + std::to_string(op));
        const unsigned saved = r.a.build;
        eq("prior B", item.priorB, saved);
        const bool oldTarget = item.oldPosition == '1' || item.oldPosition == '2';
        const bool target = item.newPosition == '1' || item.newPosition == '2';
        const auto reason = oldTarget ? Kind::Target :
                            item.oldPosition == 'Z' ? Kind::EmptyZero : Kind::EmptyNull;
        const Text pos(1, item.newPosition);
        Hooks hooks;
        hooks.getter = [&]() -> Site & { return r.s; };
        hooks.observe = [&](const Text &at) {
            if (at == "ready") {
                r.state(at, r.s, r.a, "A", "SS", Text(1, oldTarget ? 'P' : item.oldPosition),
                        item.readyVersion, op, item.nextB, true);
                const auto &pending = *r.m.waiting();
                eq("original B before old remove", saved, pending.build);
                eq("original L", 1U, pending.lease);
                eq("original reason", true, pending.reason == reason);
                const Handle original = oldTarget ? r.book.at(item.oldPosition - '1') : Handle{};
                eq("original H", full(original), full(pending.h));
                eq("no early removal", op - 1, r.m.count.removes);
                eq("no early consumption", op - 1, r.m.count.consumed);
                eq("no historical B reuse", true, std::find(history.begin(), history.end(), r.a.build) == history.end());
                history.push_back(r.a.build);
                eq("completed evidence", true, r.a.evidence);
                eq("input", item.input, r.a.model.mesh);
                eq("result proof", true, r.a.model.proof == (item.input ? Build::Completed : Build::TrustedNull));
                eq("built segments", target ? 2U : 0U, r.a.model.builtSegments);
                std::cout << "  HISTORY ready L=" << r.a.lease << " savedB=" << saved
                          << " pendingOldB=" << pending.build << " newB=" << r.a.build
                          << " result=" << (target ? "Q" : item.input ? "zero" : "null")
                          << " beforeRemove=" << r.m.count.removes << " consumed=" << r.m.count.consumed << '\n';
            } else if (at == "removed") {
                r.state(at, r.s, r.a, "", "S-", "", item.readyVersion, op, item.nextB, false);
                eq("consumed exactly once", op, r.m.count.consumed);
            } else if (at == "added") {
                if (target) {
                    const unsigned number = item.newPosition - '0';
                    r.issued('A', number, 0, number);
                }
                r.state(at, r.s, r.a, "A", "SS", pos, item.finalVersion, op, item.nextB, false);
            }
        };
        mark("history assign " + std::to_string(op));
        const auto n = r.m.assign(r.a, &r.s, item.input, hooks);
        eq("normal completion", true, n.status() == Status::Completed);
        const Text &prefix = oldTarget ? REBUILD : item.oldPosition == 'N' ? FROM_NULL : fromZero;
        const Text commit = target ? COMMIT : item.newPosition == 'N' ? "commitNull " : "commitZero ";
        r.events(prefix + GET + REMOVE + ADD + commit + RETURN);
        r.state("returned", r.s, r.a, "A", "SS", pos, item.finalVersion, 0, item.nextB, false);
        eq("one add per build", op + 1, r.m.count.adds);
        eq("one remove per rebuild", op, r.m.count.removes);
        eq("one consumption per rebuild", op, r.m.count.consumed);
    }
    eq("distinct completed builds", 8U, history.size());
    r.finish({8,7, 2,7,7,0, 2,2,7,0,0, 6,2,7,7,7,7,""});
}

void interruptedBuild() {
    Trial r("BuildInterrupted");
    r.seed(false);
    const auto saved = r.a.build;
    int marker = 0;
    Hooks hooks;
    hooks.observe = [&](const Text &at) {
        if (at == "initialized") {
            r.state(at, r.s, r.a, "A", "SS", "N", 1, 1, 1, true);
            eq("old evidence expired", false, r.a.evidence);
            eq("old pending B", saved, r.m.waiting()->build);
            throw Fault{&marker};
        }
    };
    mark("interrupt before completion");
    try {
        r.m.assign(r.a, &r.s, &r.q, hooks);
        fail("build exception", "propagated", "swallowed");
    } catch (const Fault &fault) {
        mark("failed build");
        eq("fault identity", &marker, fault.identity);
        ++r.caught;
    }
    eq("no new completed B", saved, r.a.build);
    eq("no valid evidence", false, r.a.evidence);
    eq("no successful rebuild", 0U, r.m.count.built);
    r.events("protect oldNull RevokedAwaitRemoval expireBuild destroy initialize STOP/exception cancelAction cancelPending rethrow ");
    r.state("failed", r.s, r.a, "A", "SS", "-", 0, 0, 1, false);
    r.finish({1,0, 0,1,0,1, 0,0,0,0,0, 1,0,1,0,0,0,"exception"});
}
} // namespace

int main() {
    group1();
    group2();
    group3();
    group4();
    group5();
    std::cout << "PASS all 15 trajectories\n";
    buildHistory();
    interruptedBuild();
    std::cout << "PASS both build identity checks\n";
    return 0;
}

#include "FakeSceneConflict.h"
#include "InstanceTableTestHooks.h"

#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string_view>

namespace fake {
std::string context;

[[noreturn]] void fail(const std::string &field, const std::string &want, const std::string &got) {
    std::cerr << "FAIL " << context << " " << field << " expected=[" << want << "] actual=[" << got << "]\n";
    std::exit(EXIT_FAILURE);
}

void require(bool ok, const char *want, const char *got) {
    if (!ok) {
        fail("guard", want, got);
    }
}

template <class T, class U>
void check(const std::string &field, const T &want, const U &got) {
    if (!(want == got)) {
        std::ostringstream a, b;
        a << want;
        b << got;
        fail(field, a.str(), b.str());
    }
}
} // namespace fake

// The fixture can observe open tables only through Scene::observe. The adapter
// never needs this friend. No read of an invalidated table is used as evidence.
namespace cc::scene {
struct InstanceTableTest {
    static std::string snapshot(const InstanceTable &t, const std::vector<fake::Locator> &positions,
                                const std::vector<fake::Kind> &kinds, uint64_t id) {
        std::ostringstream s;
        s << id << '/' << t._tableId << '/' << t._structureVersion << '/' << t._batch << '/'
          << static_cast<unsigned>(t._phase) << '/' << t._freeHead << std::hexfloat;
        const auto storage = [&](const auto &v) {
            s << '|' << static_cast<const void *>(v.data()) << '/' << v.size() << '/' << v.capacity();
        };
        storage(t._slots);
        for (const auto &slot : t._slots) {
            s << ' ' << slot.row << '/' << slot.generation << '/' << slot.nextFree;
        }
        storage(t._bounds);
        for (const auto &b : t._bounds) {
            s << ' ' << b.centerX << ' ' << b.centerY << ' ' << b.centerZ
              << ' ' << b.halfX << ' ' << b.halfY << ' ' << b.halfZ;
        }
        storage(t._owners);
        for (const void *owner : t._owners) {
            s << ' ' << owner;
        }
        storage(positions);
        for (const auto &p : positions) {
            s << ' ' << p.slot << '/' << p.generation;
        }
        const auto column = [&](const auto &v) {
            storage(v);
            for (auto item : v) {
                s << ' ' << static_cast<uint32_t>(item);
            }
        };
        column(kinds);
        column(t._rowToSlot);
        column(t._layers);
        column(t._visFlags);
        column(t._states);
        return s.str();
    }

    static uint64_t version(const InstanceTable &t, const std::vector<fake::Locator> &,
                            const std::vector<fake::Kind> &, uint64_t) {
        return t._structureVersion;
    }

    static void verify(const InstanceTable &t, const std::vector<fake::Locator> &positions,
                       const std::vector<fake::Kind> &kinds, uint64_t id, const fake::Legacy &old) {
        using namespace fake;
        check("usable", true, t.isUsable());
        check("position length", old.models.size(), positions.size());
        check("class length", old.models.size(), kinds.size());
        size_t targets = 0;
        for (size_t i = 0; i < old.models.size(); ++i) {
            const auto *model = old.models[i];
            check("current M", &old, model->scene);
            check("current N", &old, model->destination);
            const auto p = positions[i];
            if (model->source == Source::Terrain) {
                require(kinds[i] == Kind::Excluded && p.slot == UINT32_MAX && p.generation == 0,
                        "excluded with empty locator", "invalid terrain position");
                continue;
            }
            ++targets;
            require(kinds[i] == Kind::Target && t.contains({id, p.slot, p.generation}),
                    "live target", "unresolved position");
            const auto row = t._slots.at(p.slot).row;
            check("reverse slot", p.slot, t._rowToSlot.at(row));
            check("position owner", static_cast<const void *>(model), t._owners.at(row));
        }
        check("registered rows", targets, t._owners.size());
    }
};
} // namespace cc::scene

namespace {
using namespace conflict;
using Observer = cc::scene::InstanceTableTest;
namespace hooks = cc::scene::instanceTableTest;
using Text = std::string;

template <class T>
struct Override {
    T &setting;
    T saved;
    Override(T &value, T replacement) : setting(value), saved(value) { setting = replacement; }
    ~Override() { setting = saved; }
};

Scene firstScene(Pilot &pilot, uint64_t version) {
    Override<uint64_t> initial(hooks::initialVersion, version);
    return Scene(pilot, 'S', 1);
}

Text full(Handle h) {
    return std::to_string(h.tableId) + "/" + std::to_string(h.slot) + "/" + std::to_string(h.generation);
}

Text order(const Scene &scene) {
    Text result;
    for (auto *m : scene.old.models) {
        result += m->role;
    }
    return result;
}

void counts(const Scene &scene, size_t adds, size_t removes, size_t compared) {
    check("old adds", adds, scene.old.adds);
    check("old removes", removes, scene.old.removes);
    check("old finds", removes, scene.old.finds);
    check("old comparisons", compared, scene.old.comparisons);
}

struct Issued {
    Scene *scene;
    Handle h;
};

struct Run {
    Pilot p;
    Mesh mesh{2, 3, false};
    Scene s;
    Scene t{p, 'T', 2};
    Scene u{p, 'U', 3};
    Scene *currentS{&s};
    Actor a{{'A', Source::Ordinary, &mesh, Build::Completed, 2, &s.old}};
    Actor b{{'B', Source::Ordinary, &mesh, Build::Completed, 2, &s.old}};
    Actor c{{'C', Source::Ordinary, &mesh, Build::Completed, 2, &s.old}};
    Actor d{{'D', Source::Ordinary, &mesh, Build::Completed, 2, &s.old}};
    Actor x{{'X', Source::Terrain, nullptr, Build::NotBuilt, 0, &s.old}};
    std::vector<Issued> book;
    Text name;
    size_t cursor{0};
    unsigned priorCandidates{0}, priorCommits{0}, priorConfirmations{0}, priorInvalidated{0};

    explicit Run(Text test, uint64_t version = 1) : s(firstScene(p, version)), name(std::move(test)) {
        context = name + " start";
        check("restored initialVersion", 1U, hooks::initialVersion);
        std::cout << "\nBEGIN " << name << '\n';
    }

    char addressOf(const Legacy *which, const Scene &current) const {
        if (!which) return '-';
        if (which == &current.old) return current.address;
        if (which == &s.old) return 'S';
        if (which == &t.old) return 'T';
        if (which == &u.old) return 'U';
        fail("scene", "known receiver", "unrecognized");
    }

    Text owners(Actor &who, const Scene &current) const {
        if (!who.alive) return "released";
        const auto &model = who.get();
        return Text{addressOf(model.destination, current), addressOf(model.scene, current)};
    }

    // Handwritten expected order, N/M, event sequence and logical live ids are
    // supplied by the caller. Keep the observer outside of all old find counts.
    void step(const Text &label, Scene &receiver, Actor &who, const Text &list, const Text &nm,
              const Text &events, const Text &live) {
        context = name + " " + label;
        const auto actual = p.trace.substr(cursor);
        cursor = p.trace.size();
        const auto relation = owners(who, receiver);
        std::cout << context << " receiver=" << receiver.address << '#' << receiver.old.lifetime
                  << " old=[" << order(receiver) << "] S/T/U=[" << order(*currentS) << '/' << order(t) << '/' << order(u)
                  << "] N/M=" << relation << " events=[" << actual << "]"
                  << " candidate/commit/confirm/void/usable=" << p.candidates << '/' << p.commits << '/'
                  << p.confirmations << '/' << p.invalidated << '/' << p.active
                  << " lastCandidate=" << full(p.lastCandidate) << " joint=" << full(p.lastAttempt)
                  << " owner=" << p.attemptedOwner << " insert/joint/revoked=" << p.insertCalls << '/'
                  << p.jointCalls << '/' << p.removed << " old(+/-/cmp)=" << receiver.old.adds << '/'
                  << receiver.old.removes << '/' << receiver.old.comparisons
                  << " recheck=" << p.searches << '/' << p.compared << " recover=" << p.recoveries << '/'
                  << p.recoveryCompared << " firstStop=" << (p.stopped ? p.cause : "-")
                  << " touches=" << p.touches << " illegal=" << p.illegal
                  << " delta(candidate/commit/confirm/void)=" << p.candidates - priorCandidates << '/'
                  << p.commits - priorCommits << '/' << p.confirmations - priorConfirmations << '/'
                  << p.invalidated - priorInvalidated << " postStopTouches=" << (p.stopped ? p.touches - p.stopTouches : 0)
                  << '\n';
        priorCandidates = p.candidates;
        priorCommits = p.commits;
        priorConfirmations = p.confirmations;
        priorInvalidated = p.invalidated;
        check("legacy order", list, order(receiver));
        check("N/M", nm, relation);
        check("event order", events, actual);
        check("usable count", live.size(), p.active);
        if (p.stopped) {
            check("unrelated U maintenance gate", false, u.enabled());
            check("S gate", false, s.enabled());
            check("T gate", false, t.enabled());
            check("receiver gate", false, receiver.enabled());
        }
        Text found;
        for (size_t i = 0; i < book.size(); ++i) {
            const auto &item = book[i];
            if (item.scene && item.scene->available(item.h)) {
                found += static_cast<char>('1' + i);
            }
        }
        check("available H", live, found);
        if (receiver.enabled()) {
            receiver.observe([&](const auto &table, const auto &positions, const auto &classes, auto id) {
                Observer::verify(table, positions, classes, id, receiver.old);
            });
        }
        if (p.stopped) check("post-stop access", p.stopTouches, p.touches);
        if (receiver.locallyClosed) check("post-seal access", receiver.localCloseTouches, receiver.touchCount());
        check("prohibited accesses", 0U, p.illegal);
    }

    Handle grant(Scene &site, Actor &who, const Text &list, const Text &nm, const Text &live,
                 uint32_t slot, uint32_t generation = 1) {
        const char role = who.get().role;
        context = name + " +" + role;
        const auto h = site.attach(who);
        require(h.tableId != 0, "full handle", "no registration");
        check("granted slot", slot, h.slot);
        check("granted generation", generation, h.generation);
        for (const auto &prior : book) {
            check("table scope", prior.scene == &site, prior.h.tableId == h.tableId);
            check("unique H", false, same(prior.h, h));
        }
        book.push_back({&site, h});
        std::cout << "  H" << book.size() << '=' << full(h) << " owner=" << role << '\n';
        step(Text("+") + role, site, who, list, nm,
             Text("attach append 07+") + role + ":absent branchDone insert candidate commit confirmed ", live);
        return h;
    }

    void terrain(const Text &list, const Text &live) {
        check("terrain no handle", 0U, s.attach(x, Source::Terrain).tableId);
        step("+X", s, x, list, "SS", "attach append 07+X:absent branchDone excluded ", live);
    }

    void finish(const Text &cause, unsigned candidates, unsigned commits, unsigned confirmed,
                unsigned invalidated, unsigned active, unsigned attempts, unsigned joint, unsigned removed) {
        context = name + " summary";
        check("first stop", cause, p.cause);
        check("global stop", !cause.empty(), p.stopped);
        check("candidates", candidates, p.candidates);
        check("joint commits", commits, p.commits);
        check("outer confirmations", confirmed, p.confirmations);
        check("invalidated", invalidated, p.invalidated);
        check("active", active, p.active);
        check("insert attempts", attempts, p.insertCalls);
        check("joint attempts", joint, p.jointCalls);
        check("revoked", removed, p.removed);
        check("depth", 0U, p.depth);
        check("trace consumed", p.trace.size(), cursor);
        check("illegal table accesses", 0U, p.illegal);
        if (p.stopped) check("frozen touch count", p.stopTouches, p.touches);
        std::cout << "PASS " << name << " candidate/commit/confirm/void/usable=" << p.candidates << '/'
                  << p.commits << '/' << p.confirmations << '/' << p.invalidated << '/' << p.active
                  << " sealed=" << p.seals << " stopped=" << p.stopped << " illegal=" << p.illegal << '\n';
    }
};

const Text OK_DELETE = "find lodCleanup joint revoked invalidate detach 07-";
const Text DONE = ":present erase shift ";

void positionCases() {
    // Prove the index/version counterexample on a separate, still-open scene.
    // In the reentrant branch, the version must never be inspected after stop.
    {
        Run r("G1.index-control");
        r.terrain("X", "");
        r.grant(r.s, r.a, "XA", "SS", "1", 0);
        r.grant(r.s, r.c, "XAC", "SS", "12", 1);
        r.grant(r.s, r.d, "XACD", "SS", "123", 2);
        const auto before = r.s.observe(Observer::version);
        check("initial version", 4U, before);
        check("position before", 'C', r.s.old.models.at(2)->role);
        check("ordinary X hit", true, r.s.remove(r.x));
        r.step("remove-X", r.s, r.x, "ACD", "S-", "find lodCleanup detach 07-X:present erase shift ", "123");
        const auto after = r.s.observe(Observer::version);
        check("unchanged table version", before, after);
        check("C moved", 'C', r.s.old.models.at(1)->role);
        check("position after", 'D', r.s.old.models.at(2)->role);
        std::cout << "  live control: v=" << before << " -> " << after << " old[2]=C -> D\n";
        counts(r.s, 4, 1, 1);
        r.finish("", 3, 3, 3, 0, 3, 3, 0, 0);
    }
    for (int mode = 0; mode != 3; ++mode) {
        Run r(mode == 0 ? "G1.stable" : mode == 1 ? "G1.reentrant" : "G1.untrusted");
        r.terrain("X", "");
        r.grant(r.s, r.a, "XA", "SS", "1", 0);
        const auto hc = r.grant(r.s, r.c, "XAC", "SS", "12", 1);
        r.grant(r.s, r.d, "XACD", "SS", "123", 2);
        check("version before callback", 4U, r.s.observe(Observer::version));
        const auto callback = [&] {
            counts(r.s, 4, 1, 3);
            check("old position 2", 'C', r.s.old.models.at(2)->role);
            if (mode == 0) {
                r.p.event("declared");
            } else if (mode == 1) {
                check("inner old hit", true, r.s.remove(r.x));
                r.step("inner-X", r.s, r.x, "ACD", "S-",
                       "find lodCleanup call STOP/reentry find lodCleanup detach 07-X:present erase ", "");
                check("C moved", 'C', r.s.old.models.at(1)->role);
                check("old index now D", 'D', r.s.old.models.at(2)->role);
                check("C still attached", "SS", r.owners(r.c, r.s));
                counts(r.s, 4, 2, 4);
                std::cout << "  old[2]=D C-at=1 stop-before=inner-find no table read after stop\n";
            } else {
                r.p.unexpectedCallback();
                r.step("callback-only", r.s, r.c, "XACD", "SS",
                       "find lodCleanup call STOP/reentry untrustedCallback ", "");
            }
        };
        check("outer hit", true, r.s.remove(r.c, callback));
        check("D ownership", "SS", r.owners(r.d, r.s));
        check("A ownership", "SS", r.owners(r.a, r.s));
        if (mode == 0) {
            r.step("-C", r.s, r.c, "XAD", "S-",
                   "find lodCleanup call declared return recheck joint revoked invalidate detach 07-C:present erase shift ",
                   "13");
            counts(r.s, 4, 1, 3);
            check("second find", 1U, r.p.searches);
            check("second comparisons", 3U, r.p.compared);
            check("no recovery", 0U, r.p.recoveries);
            check("revoked C", full(hc), full(r.p.lastAttempt));
            r.finish("", 3, 3, 3, 0, 2, 3, 1, 1);
        } else {
            r.step("outer-C", r.s, r.c, mode == 1 ? "AD" : "XAD", "S-",
                   "return recover detach 07-C:present erase ", "");
            counts(r.s, 4, mode == 1 ? 2 : 1, mode == 1 ? 4 : 3);
            check("no side lookup", 0U, r.p.searches);
            check("legacy recovery", 1U, r.p.recoveries);
            check("recovery comparisons", mode == 1 ? 2U : 3U, r.p.recoveryCompared);
            r.finish("reentry", 3, 3, 3, 3, 0, 3, 0, 0);
        }
    }
}

void migration(bool delayed) {
    Run r(delayed ? "G2.delayed" : "G2.public");
    const auto h1 = r.grant(r.s, r.a, "A", "SS", "1", 0);
    check("S hit", true, r.s.remove(r.a));
    r.step("leave-S", r.s, r.a, "", "S-", OK_DELETE + "A" + DONE, "");
    const Notice prior = r.s.completion();
    r.p.moveNode(r.a, r.t.old);
    r.step("move-node", r.t, r.a, "", "T-", "writeN ", "");
    const auto h2 = r.grant(r.t, r.a, "A", "TT", "2", 0);
    counts(r.s, 1, 1, 1);
    if (!delayed) {
        check("public T hit", true, r.t.remove(r.a));
        r.step("public-T", r.t, r.a, "", "T-", OK_DELETE + "A" + DONE, "");
        check("removed H2", full(h2), full(r.p.lastAttempt));
        counts(r.t, 1, 1, 1);
        r.finish("", 2, 2, 2, 0, 0, 2, 2, 2);
        return;
    }
    const auto originalT = r.t.observe(Observer::snapshot);
    check("S miss", false, r.s.remove(r.a));
    r.step("public-S", r.s, r.a, "", "TT", "find warnMiss ", "2");
    check("one warning", 1U, r.s.warnings);
    const auto before = r.s.observe(Observer::snapshot);
    check("S stale", true, r.s.notify(prior) == Delivery::Stale);
    check("old h1", false, r.s.isolated(h1, r.a));
    check("unchanged S", before, r.s.observe(Observer::snapshot));
    r.step("old-notice-and-H1", r.s, r.a, "", "TT", "Stale ", "2");
    counts(r.s, 1, 2, 1);
    r.s.destroyEmptyScene();
    r.step("retire-S", r.s, r.a, "", "TT", "seal destroyScene ", "2");
    // The old address is a value. Drop the observer reference before reusing it.
    r.book.front().scene = nullptr;
    Scene fresh(r.p, prior.address, 4);
    r.currentS = &fresh;
    r.b.get().destination = &fresh.old;
    check("new lifetime", true, fresh.old.lifetime != prior.lifetime);
    const auto h3 = r.grant(fresh, r.b, "B", "SS", "23", 0);
    check("new table", true, h3.tableId != h1.tableId);
    const auto beforeFresh = fresh.observe(Observer::snapshot);
    check("old notice at new lifetime", true, fresh.notify(prior) == Delivery::Stale);
    check("H1 with B owner", false, fresh.isolated(h1, r.b));
    check("H1 with original owner", false, fresh.isolated(h1, r.a));
    r.step("same-address-old-request", fresh, r.b, "B", "SS", "Stale ", "23");
    check("S' preserved", beforeFresh, fresh.observe(Observer::snapshot));
    check("T preserved", originalT, r.t.observe(Observer::snapshot));
    check("T list", "A", order(r.t));
    check("T owner", "TT", r.owners(r.a, r.t));
    counts(fresh, 1, 0, 0);
    counts(r.t, 1, 0, 0);
    r.finish("", 3, 3, 3, 0, 2, 3, 1, 1);
}

void ownershipCases() {
    for (const Text &kind : {Text("healthy"), Text("cross"), Text("duplicate"), Text("setM"),
                             Text("clearM"), Text("moveN")}) {
        Run r("G3." + kind);
        r.grant(r.s, r.a, "A", "SS", "1", 0);
        r.b.get().destination = &r.u.old;
        const auto hu = r.grant(r.u, r.b, "B", "UU", "12", 0);
        r.d.get().destination = &r.u.old;
        if (kind == "healthy") {
            check("leave S", true, r.s.remove(r.a));
            r.step("-A", r.s, r.a, "", "S-", OK_DELETE + "A" + DONE, "2");
            r.p.moveNode(r.a, r.t.old);
            r.step("move", r.t, r.a, "", "T-", "writeN ", "2");
            r.grant(r.t, r.a, "A", "TT", "23", 0);
            r.grant(r.u, r.d, "BD", "UU", "234", 1);
            check("remove D", true, r.u.remove(r.d));
            r.step("U-D", r.u, r.d, "B", "U-", OK_DELETE + "D" + DONE, "23");
            counts(r.s, 1, 1, 1);
            counts(r.t, 1, 0, 0);
            counts(r.u, 2, 1, 2);
            r.finish("", 4, 4, 4, 0, 2, 4, 2, 2);
            continue;
        }
        if (kind == "cross") {
            check("T no registration", 0U, r.t.attach(r.a).tableId);
            r.step("T+A", r.t, r.a, "A", "ST",
                   "STOP/otherOwner attach append 07+A:absent branchDone ", "");
            check("S retains A", "A", order(r.s));
            check("S remove", true, r.s.remove(r.a));
            r.step("S-A", r.s, r.a, "", "S-", "find lodCleanup detach 07-A:absent erase ", "");
            check("T retains A", "A", order(r.t));
            counts(r.s, 1, 1, 1);
            counts(r.t, 1, 0, 0);
            check("old U identity invalidated", false, r.u.available(hu));
            check("U no registration", 0U, r.u.attach(r.d).tableId);
            r.step("U+D", r.u, r.d, "BD", "UU", "attach append 07+D:absent branchDone ", "");
            check("legacy U hit", true, r.u.remove(r.d));
            r.step("U-D", r.u, r.d, "B", "U-", "find lodCleanup detach 07-D:present erase ", "");
            ++r.p.frame;
            check("next frame U", false, r.u.available(hu));
            r.step("next-frame", r.u, r.b, "B", "UU", "", "");
            Scene v(r.p, 'V', 5);
            r.c.get().destination = &v.old;
            check("new scene no registration", 0U, v.attach(r.c).tableId);
            r.step("new-V+C", v, r.c, "C", "VV", "attach append 07+C:absent branchDone ", "");
            check("no new storage", false, v.allocated());
            counts(v, 1, 0, 0);
            counts(r.u, 2, 1, 2);
            r.finish("otherOwner", 2, 2, 2, 2, 0, 2, 0, 0);
        } else if (kind == "duplicate") {
            check("duplicate no H", 0U, r.s.attach(r.a).tableId);
            r.step("S+A", r.s, r.a, "AA", "SS", "STOP/duplicate attach append 07+A:present branchDone ", "");
            check("first hit", true, r.s.remove(r.a));
            r.step("first-A", r.s, r.a, "A", "S-", "find lodCleanup detach 07-A:present erase ", "");
            counts(r.s, 2, 1, 1);
            check("one suffix moved", 1U, r.s.old.shifted);
            counts(r.t, 0, 0, 0);
            r.finish("duplicate", 2, 2, 2, 2, 0, 2, 0, 0);
        } else {
            const bool node = kind == "moveN";
            if (node) {
                r.p.moveNode(r.a, r.t.old);
            } else {
                r.p.writeModel(r.a, kind == "setM" ? &r.t.old : nullptr);
            }
            r.step(kind, r.s, r.a, "A", node ? "TS" : kind == "setM" ? "ST" : "S-",
                   node ? "STOP/nodeSplit writeN " : "STOP/modelSplit writeM ", "");
            check("unchanged T", "", order(r.t));
            counts(r.s, 1, 0, 0);
            counts(r.t, 0, 0, 0);
            counts(r.u, 1, 0, 0);
            r.finish(node ? "nodeSplit" : "modelSplit", 2, 2, 2, 2, 0, 2, 0, 0);
        }
    }
}

void destructionCases() {
    for (const bool withB : {false, true}) {
        Run r(withB ? "G4.last-head" : "G4.last-tail");
        const auto ha = r.grant(r.s, r.a, "A", "SS", "1", 0);
        if (withB) {
            r.grant(r.s, r.b, "AB", "SS", "12", 1);
        }
        check("last-reference hit", true, r.s.remove(r.a, {}, true));
        r.step("release-A", r.s, r.a, withB ? "B" : "", "released",
               OK_DELETE + "A:present erase lastReference shift ", withB ? "2" : "");
        check("last removed handle", full(ha), full(r.p.lastAttempt));
        check("last removed owner by value", 'A', r.p.attemptedOwner);
        check("simulated death", false, r.a.alive);
        const unsigned n = withB ? 2U : 1U;
        counts(r.s, n, 1, 1);
        r.finish("", n, n, n, 0, n - 1, n, 1, 1);
    }
    {
        Run r("G4.geometry");
        r.grant(r.s, r.a, "A", "SS", "1", 0);
        r.p.destroyGeometry(r.a);
        r.step("destroy-A", r.s, r.a, "A", "SS", "STOP/geometry destroyGeometry ", "");
        check("node reference", false, r.a.nodeReference);
        check("geometry gone", 0U, r.a.get().builtSegments);
        counts(r.s, 1, 0, 0);
        r.finish("geometry", 1, 1, 1, 1, 0, 1, 0, 0);
    }
    for (const bool resume : {false, true}) {
        Run r(resume ? "G4.batch-reuse" : "G4.batch-clean");
        r.grant(r.s, r.a, "A", "SS", "1", 0);
        r.terrain("AX", "1");
        r.grant(r.s, r.b, "AXB", "SS", "12", 1);
        r.c.get().destination = &r.t.old;
        r.grant(r.t, r.c, "C", "TT", "123", 0);
        r.s.batch();
        r.step("batch", r.s, r.a, "", "S-",
               "seal detach 07-A:present destroy detach 07-X:present destroy detach 07-B:present destroy clear ", "3");
        check("sealed S", false, r.s.enabled());
        check("T remains enabled", true, r.t.enabled());
        check("destroy count", 3U, r.s.destroys);
        check("single clear", 1U, r.s.clears);
        check("one seal", 1U, r.p.seals);
        check("not globally stopped", false, r.p.stopped);
        for (auto *actor : {&r.a, &r.x, &r.b}) {
            check("detached by batch", "S-", r.owners(*actor, r.s));
            check("destroyed during batch", true, actor->get().mesh == nullptr);
        }
        counts(r.s, 3, 0, 0);
        if (!resume) {
            r.s.destroyEmptyScene();
            r.s.unregisterScene();
            r.step("destroy-and-unregister-again", r.s, r.b, "", "S-", "destroyScene ", "3");
            check("idempotent", 1U, r.p.seals);
            r.d.get().destination = &r.t.old;
            r.grant(r.t, r.d, "CD", "TT", "34", 1);
            counts(r.t, 2, 0, 0);
            r.finish("", 4, 4, 4, 2, 2, 4, 0, 0);
        } else {
            check("closed receiver no registration", 0U, r.s.attach(r.d).tableId);
            r.step("reuse-S", r.s, r.d, "D", "SS", "STOP/closedScene attach append 07+D:absent branchDone ", "");
            counts(r.s, 4, 0, 0);
            counts(r.t, 1, 0, 0);
            r.finish("closedScene", 3, 3, 3, 3, 0, 3, 0, 0);
        }
    }
}

void failureCases() {
    {
        Run r("G5.healthy");
        r.grant(r.s, r.a, "A", "SS", "1", 0);
        const auto hb = r.grant(r.s, r.b, "AB", "SS", "12", 1);
        check("B hit", true, r.s.remove(r.b));
        r.step("-B", r.s, r.b, "A", "S-", OK_DELETE + "B" + DONE, "1");
        check("exact B", full(hb), full(r.p.lastAttempt));
        counts(r.s, 2, 1, 2);
        r.finish("", 2, 2, 2, 0, 1, 2, 1, 1);
    }
    {
        Run r("G5.healthy-ABD");
        r.grant(r.s, r.a, "A", "SS", "1", 0);
        r.grant(r.s, r.b, "AB", "SS", "12", 1);
        r.grant(r.s, r.d, "ABD", "SS", "123", 2);
        counts(r.s, 3, 0, 0);
        r.finish("", 3, 3, 3, 0, 3, 3, 0, 0);
    }
    {
        Run r("G5.insert");
        r.grant(r.s, r.a, "A", "SS", "1", 0);
        {
            Override<uint64_t> limit(hooks::maxRows, 1);
            check("no public B", 0U, r.s.attach(r.b).tableId);
        }
        check("maxRows restored", UINT32_MAX, hooks::maxRows);
        r.step("+B-limit", r.s, r.b, "AB", "SS",
               "attach append 07+B:absent branchDone insert STOP/insert ", "");
        check("no B candidate", 1U, r.p.candidates);
        check("no retry", 2U, r.p.insertCalls);
        check("no public D", 0U, r.s.attach(r.d).tableId);
        r.step("+D-restored", r.s, r.d, "ABD", "SS", "attach append 07+D:absent branchDone ", "");
        counts(r.s, 3, 0, 0);
        r.finish("insert", 1, 1, 1, 1, 0, 2, 0, 0);
    }
    {
        Run r("G5.position");
        const auto ha = r.grant(r.s, r.a, "A", "SS", "1", 0);
        r.s.nextWrite = PositionWrite::FailOnce;
        check("no public B", 0U, r.s.attach(r.b).tableId);
        r.step("+B-position-fault", r.s, r.b, "AB", "SS",
               "attach append 07+B:absent branchDone insert candidate STOP/position ", "");
        check("candidate B by value", full({ha.tableId, 1, 1}), full(r.p.lastCandidate));
        check("no usable B", false, r.s.available(r.p.lastCandidate));
        counts(r.s, 2, 0, 0);
        r.finish("position", 2, 1, 1, 2, 0, 2, 0, 0);
    }
    for (const bool inject : {false, true}) {
        Run r(inject ? "G5.required" : "G5.isolated");
        const auto hc = r.grant(r.s, r.c, "C", "SS", "1", 0);
        const auto hd = r.grant(r.s, r.d, "CD", "SS", "12", 1);
        if (!inject) {
            const auto before = r.s.observe(Observer::snapshot);
            check("isolated wrong owner", false, r.s.isolated(hc, r.d));
            check("entire table unchanged", before, r.s.observe(Observer::snapshot));
            r.step("H1-with-D", r.s, r.c, "CD", "SS", "", "12");
            counts(r.s, 2, 0, 0);
            check("valid C hit", true, r.s.remove(r.c));
            r.step("-C", r.s, r.c, "D", "S-", OK_DELETE + "C" + DONE, "2");
            check("correct joint h", full(hc), full(r.p.lastAttempt));
            counts(r.s, 2, 1, 1);
            r.finish("", 2, 2, 2, 0, 1, 2, 1, 1);
        } else {
            r.s.copyPosition(1, 0);
            check("legacy C hit", true, r.s.remove(r.c));
            r.step("-C-with-D-locator", r.s, r.c, "D", "S-",
                   "find lodCleanup joint STOP/jointRejected detach 07-C:present erase ", "");
            check("sent D handle", full(hd), full(r.p.lastAttempt));
            check("original owner C", 'C', r.p.attemptedOwner);
            check("D still attached", "SS", r.owners(r.d, r.s));
            counts(r.s, 2, 1, 1);
            r.finish("jointRejected", 2, 2, 2, 2, 0, 2, 1, 0);
        }
    }
    {
        Run r("G5.limit", UINT64_MAX - 1);
        const auto ha = r.grant(r.s, r.a, "A", "SS", "1", 0);
        const auto v = r.s.observe(Observer::version);
        check("last legal version", UINT64_MAX, v);
        std::cout << "  pre-removal version=" << v << " restored initialVersion=" << hooks::initialVersion << '\n';
        check("old A hit", true, r.s.remove(r.a));
        r.step("-A-at-MAX", r.s, r.a, "", "S-",
               "find lodCleanup joint STOP/jointRejected detach 07-A:present erase ", "");
        check("matching handle", full(ha), full(r.p.lastAttempt));
        check("matching owner", 'A', r.p.attemptedOwner);
        counts(r.s, 1, 1, 1);
        r.finish("jointRejected", 1, 1, 1, 1, 0, 1, 1, 0);
    }
}
} // namespace

int main() {
    positionCases();
    migration(false);
    migration(true);
    ownershipCases();
    destructionCases();
    failureCases();
    std::cout << "PASS all five groups\n";
    return 0;
}

#pragma once

#include "FakeScene.h"

#include <functional>
#include <memory>
#include <optional>
#include <sstream>
#include <utility>

namespace action {
using namespace fake;
using Text = std::string;

// The test sets the case before entry. Internal calls narrow the diagnostic
// before doing any work, including checks inside the legacy implementation.
void mark(const Text &step);

inline Text full(Handle h) {
    return std::to_string(h.tableId) + "/" + std::to_string(h.slot) + "/" + std::to_string(h.generation);
}

inline bool same(Handle a, Handle b) {
    return a.tableId == b.tableId && a.slot == b.slot && a.generation == b.generation;
}

struct Actor {
    Model model;
    const unsigned component;
    const unsigned lease;
    unsigned build{0}; // Last completed build. Zero means none has completed.
    bool nodeRef{false}, evidence{false}, enabled{true};
};

struct Site {
    const char name;
    FakeScene base;
    bool sealed{false}, alive{true};
    unsigned registered{0};

    Site(char label, uint64_t life) : name(label), base(life) {}
    Legacy &old() {
        require(alive, "live legacy scene", "access to a destroyed scene");
        return base.old;
    }
    Text list() {
        Text out;
        for (const auto *model : old().models) out += model->role;
        return out;
    }
};

enum class Phase { Destroy, Initialize, Build, Get, Remove, Add, Finish };
enum class Caller { Renderer, Getter, Other };
enum class Status { Running, Completed, Cancelled };
enum class Reply { Stale, Unproven };

class Machine;

// Only a real invocation can originate a receipt. It owns no scene or model.
class Notice {
    friend class Machine;
    struct Record {
        unsigned serial;
        Status status{Status::Running};
    };
    std::shared_ptr<Record> record;
    explicit Notice(unsigned serial) : record(std::make_shared<Record>(Record{serial})) {}
public:
    Notice() = default;
    unsigned id() const { return record ? record->serial : 0; }
    Status status() const { return record ? record->status : Status::Running; }
};

struct Hooks {
    std::function<void(const Text &)> observe;
    std::function<void()> afterBuild;
    std::function<Site &()> getter;
    std::function<void()> afterRemove;
    std::function<void()> tail;
    enum class Route { Direct, Forward } route{Route::Direct};
    enum class ReturnPath { Normal, DropProof } returnPath{ReturnPath::Normal};
};

struct Counts {
    unsigned adds{0}, removes{0}, mr{0}, callback{0}, other{0}, getters{0}, finally{0};
    unsigned earlySearch{0}, earlyCompared{0}, originalFind{0}, originalCompared{0};
    unsigned destroyed{0}, initialized{0}, built{0}, revoked{0}, earlyRevoked{0};
    unsigned created{0}, consumed{0}, cancelled{0}, candidates{0}, commits{0}, empty{0};
    unsigned successes{0}, invalidated{0}, live{0}, checks{0}, matched{0}, refused{0};
    unsigned touches{0}, reads{0}, illegal{0}, exceptions{0}, unregistered{0};
};

struct Relation {
    unsigned action{0}, component{0}, lease{0}, build{0};
    const Model *object{nullptr};
    uint64_t life{0};
    Kind reason{Kind::EmptyNull};
    Handle h{};
};

class Machine {
    struct Operation {
        Notice notice;
        Actor *actor;
        unsigned component, lease;
        uint64_t life;
        Phase next;
        std::optional<Relation> original;
        bool submitted{false};
    };

    // Kept only in the initiating renderer's local stack frame. Observers and
    // old scene calls get a Notice, never this initiating capability.
    struct Permit {
        Notice notice;
        unsigned component;
        unsigned lease;
        const Model *object;
    };
    struct StepProof {
        const Permit &owner;
        const Phase phase;
        const Site *receiver;
        const uint64_t lifetime;
        bool used{false};

        StepProof(const Permit &p, Phase step, const Site *site)
        : owner(p), phase(step), receiver(site), lifetime(site ? site->base.old.lifetime : 0) {}
        StepProof(const StepProof &) = delete;
        StepProof &operator=(const StepProof &) = delete;
        void consume() {
            require(!used, "unused step proof", "proof reused");
            used = true;
        }
    };
    std::optional<Operation> current;
    std::optional<Relation> pending;
    unsigned serial{0}, builds{0}, stopTouches{0}, stopReads{0};

    void event(const Text &token) { trace += token + " "; }

    void oldEvents(Site &site, size_t start) {
        trace += site.old().events.substr(start);
    }

    void stop(const Text &why) {
        if (stopped) return;
        stopped = true;
        first = why;
        stopTouches = count.touches;
        stopReads = count.reads;
        event("STOP/" + why);
        if (current) {
            current->notice.record->status = Status::Cancelled;
            current.reset();
            event("cancelAction");
        }
        if (pending) {
            pending.reset();
            ++count.cancelled;
            event("cancelPending");
        }
        count.invalidated += count.live;
        count.live = 0;
    }

    Table &access(Site &site) {
        if (stopped || site.sealed || !site.alive) {
            ++count.illegal;
            require(false, "open table", "closed storage access");
        }
        ++count.touches;
        return site.base.table;
    }

    // Both fixture setup and a rebuild issue B only at successful completion.
    // The model's proof and geometry describe the result independently of B.
    void completeBuild(Actor &actor, const Mesh *mesh) {
        require(actor.nodeRef && (!mesh || mesh->segments || mesh->zeroAllowed),
                "completed build with proven result", "incomplete or unproven build");
        require(builds != UINT32_MAX, "fresh build identity", "build counter exhausted");
        actor.model.mesh = mesh;
        actor.model.builtSegments = mesh ? mesh->segments : 0;
        actor.model.proof = mesh ? Build::Completed : Build::TrustedNull;
        actor.build = ++builds;
        actor.evidence = true;
    }

    Kind classify(Actor &actor) {
        require(!stopped, "active admission", "admission after stop");
        ++count.reads;
        const auto &m = actor.model;
        require(actor.evidence && actor.build != 0 && actor.nodeRef && m.source == Source::Ordinary,
                "trusted model and completed evidence", "untrusted geometry");
        if (!m.mesh) {
            require(m.proof == Build::TrustedNull && !m.builtSegments, "proven null", "bad null");
            return Kind::EmptyNull;
        }
        require(m.proof == Build::Completed && m.builtSegments == m.mesh->segments,
                "current build complete", "unproven build");
        if (!m.builtSegments) {
            require(m.mesh->zeroAllowed, "proven legal zero", "unproven zero");
            return Kind::EmptyZero;
        }
        return Kind::Target;
    }

    bool authorized(const StepProof *proof, Phase phase, const Actor &actor, const Site *receiver) const {
        if (!current || !proof || proof->used || proof->phase != phase || proof->receiver != receiver ||
            proof->lifetime != current->life) return false;
        const auto *permit = &proof->owner;
        const auto &o = *current;
        return permit->notice.record == o.notice.record && o.notice.status() == Status::Running &&
               o.next == phase && o.actor == &actor && permit->object == &actor.model &&
               o.component == actor.component && permit->component == actor.component &&
               o.lease == actor.lease && permit->lease == actor.lease &&
               (!receiver || (receiver->alive && !receiver->sealed && o.life == receiver->base.old.lifetime));
    }

    void advance(const Permit &permit, Phase from, Phase to, Actor &actor, const Site *site) {
        if (stopped) return;
        StepProof proof(permit, from, site);
        if (!authorized(&proof, from, actor, site)) {
            stop("step");
            return;
        }
        proof.consume();
        current->next = to;
    }

    void prepare(Site &site, Actor &actor) {
        mark("early lookup and revocation");
        auto &base = site.base;
        auto &old = site.old();
        const auto kind = classify(actor);
        ++count.earlySearch;
        size_t i = 0;
        for (; i < old.models.size(); ++i) {
            ++count.earlyCompared;
            if (old.models[i] == &actor.model) break;
        }
        if (i == old.models.size() || actor.model.scene != &old || actor.model.destination != &old ||
            base.classes.at(i) != kind || pending) {
            stop("oldRelation");
            return;
        }
        current->life = old.lifetime;
        const auto p = base.positions.at(i);
        Handle h{};
        if (kind == Kind::Target) {
            h = {base.tableId, p.slot, p.generation};
            if (!access(site).eraseIfOwner(h, old.models[i])) {
                stop("earlyErase");
                return;
            }
            ++count.revoked;
            ++count.earlyRevoked;
            --count.live;
            --site.registered;
            base.positions[i] = {};
            event("earlyErase");
        } else {
            require(p.slot == UINT32_MAX && !p.generation, "empty original position", "unexpected locator");
            event(kind == Kind::EmptyNull ? "oldNull" : "oldZero");
        }
        current->original = Relation{current->notice.id(), actor.component, actor.lease, actor.build,
                                     &actor.model, old.lifetime, kind, h};
        pending = current->original;
        ++count.created;
        event("RevokedAwaitRemoval");
    }

    // Re-find the old object. Geometry now belongs to the new build and cannot
    // be used to decide what the old position meant.
    bool matchesPending(const Actor &actor, Site &site, size_t index) {
        if (!pending || !current || !current->original) return false;
        const auto &r = *pending;
        const auto &old = *current->original;
        const auto &base = site.base;
        const auto loc = base.positions.at(index);
        return r.action == current->notice.id() && r.component == actor.component &&
               r.lease == actor.lease && r.object == &actor.model && r.life == site.old().lifetime &&
               actor.model.scene == &site.old() && actor.model.destination == &site.old() &&
               site.old().models.at(index) == r.object && base.classes.at(index) == r.reason &&
               loc.slot == UINT32_MAX && loc.generation == 0 &&
               old.action == r.action && old.object == r.object && old.life == r.life &&
               old.component == r.component && old.lease == r.lease && old.build == r.build &&
               r.build != 0 && actor.evidence && actor.build > r.build &&
               old.reason == r.reason && same(old.h, r.h);
    }

    void remove(Site &site, Actor &actor, Caller caller, StepProof *permit) {
        mark("remove dispatch");
        const bool raw = caller == Caller::Getter;
        if (!stopped && raw && current) stop("getterRemove");
        const char *origin = raw ? "callbackRemove" : caller == Caller::Renderer ? "MRremove" : "otherRemove";
        event(origin);
        if (raw) ++count.callback;
        else if (caller == Caller::Renderer) ++count.mr;
        else ++count.other;
        auto &old = site.old();
        ++count.removes;
        ++count.originalFind;
        const auto prior = old.comparisons;
        const size_t cursor = old.events.size();
        const size_t index = old.findForRemoval(actor.model);
        count.originalCompared += static_cast<unsigned>(old.comparisons - prior);
        oldEvents(site, cursor);

        if (!stopped) {
            mark("pending remove authorization");
            ++count.checks;
            event("checkRemove");
            if (!authorized(permit, Phase::Remove, actor, &site) || !matchesPending(actor, site, index)) {
                stop("relation");
            } else {
                ++count.matched;
                event("sameRelation");
                if (caller != Caller::Renderer) {
                    ++count.refused;
                    event("refuseOrigin");
                    stop("origin");
                } else {
                    permit->consume();
                    current->next = Phase::Add;
                    pending.reset();
                    ++count.consumed;
                    event("consume");
                }
            }
        }

        mark("legacy cleanup detach 07 erase");
        const size_t before = old.events.size();
        old.cleanup();
        old.detachAndErase(index);
        oldEvents(site, before);
        if (!stopped) {
            site.base.positions.erase(site.base.positions.begin() + index);
            site.base.classes.erase(site.base.classes.begin() + index);
        }
    }

    // These are distinct call sites, deliberately forwarding the exact same
    // context, arguments and permit. Only the first is the authorized issuer.
    void rendererRemove(Site &site, Actor &actor, StepProof &permit) {
        remove(site, actor, Caller::Renderer, &permit);
    }
    void otherForwarder(Site &site, Actor &actor, StepProof &permit) {
        remove(site, actor, Caller::Other, &permit);
    }

    void add(Site &site, Actor &actor, StepProof *permit) {
        mark("add preflight");
        Kind kind = Kind::EmptyNull;
        if (!stopped) {
            if (!authorized(permit, Phase::Add, actor, &site) || pending ||
                actor.model.scene || actor.model.destination != &site.old()) {
                stop("addAuthority");
            } else {
                permit->consume();
                kind = classify(actor);
            }
        }
        mark("legacy attach append 07");
        auto &old = site.old();
        const auto cursor = old.events.size();
        old.add(actor.model);
        ++count.adds;
        oldEvents(site, cursor);
        if (stopped) return;
        mark("candidate and position commit");
        auto &base = site.base;
        if (old.models.back() != &actor.model || actor.model.scene != &old ||
            actor.model.destination != &old || old.models.size() != base.positions.size() + 1 ||
            base.positions.size() != base.classes.size()) {
            stop("postAdd");
            return;
        }
        Handle h{};
        if (kind == Kind::Target) {
            h = access(site).insert(&actor.model);
            if (!h.tableId) {
                stop("insert");
                return;
            }
            last = h;
            ++count.candidates;
            event("candidate");
            if (base.tableId == 0) base.tableId = h.tableId;
            require(base.tableId == h.tableId, "one table lifetime", "table changed");
        }
        base.positions.push_back({h.slot, h.generation});
        base.classes.push_back(kind);
        if (kind == Kind::Target) {
            ++count.commits;
            ++site.registered;
            ++count.live;
            event("commit");
        } else {
            ++count.empty;
            event(kind == Kind::EmptyNull ? "commitNull" : "commitZero");
        }
        current->submitted = true;
        current->next = Phase::Finish;
    }

    void finish(StepProof *permit, Actor &actor, Site &site) {
        mark("outer completion proof");
        if (stopped) return;
        if (!authorized(permit, Phase::Finish, actor, &site) || pending || !current->submitted) {
            stop("finishProof");
            return;
        }
        permit->consume();
        current->notice.record->status = Status::Completed;
        current.reset();
        ++count.successes;
        event("confirmed");
    }

    void interrupt(const Permit &permit, const Actor &actor) {
        mark("exception exit");
        if (stopped) return;
        require(current && current->notice.record == permit.notice.record &&
                    permit.object == &actor.model && permit.component == actor.component &&
                    permit.lease == actor.lease,
                "original exceptional owner", "mismatched exception");
        stop("exception");
    }

    void refreshEnd() {
        mark("legacy refresh finally");
        ++count.finally;
        event("finally");
    }

    void visit(const Hooks &hooks, const Text &name) {
        mark(name);
        if (hooks.observe) hooks.observe(name);
    }

    // The outer owner alone retains the private permit through setter tail.
    // A first build has no old scene and is associated at getter return.
    Notice execute(Actor &actor, Site *oldSite, const Mesh *input, bool rebuild, const Hooks &hooks) {
        mark("open outer operation");
        require(!current && !stopped, "idle active trial", "overlapping driver invocation");
        Notice receipt(++serial);
        current = Operation{receipt, &actor, actor.component, actor.lease, 0,
                            rebuild ? (oldSite ? Phase::Destroy : Phase::Initialize) : Phase::Get,
                            std::nullopt, false};
        const Permit permit{receipt, actor.component, actor.lease, &actor.model};
        event("protect");
        try {
            if (rebuild) {
                if (oldSite) prepare(*oldSite, actor);
                actor.evidence = false;
                event("expireBuild");
                if (oldSite) {
                    visit(hooks, "destroy-entry");
                    mark("destroy");
                    advance(permit, Phase::Destroy, Phase::Initialize, actor, oldSite);
                    actor.nodeRef = false;
                    actor.model.mesh = nullptr;
                    actor.model.builtSegments = 0;
                    actor.model.proof = Build::NotBuilt;
                    ++count.destroyed;
                    event("destroy");
                    visit(hooks, "destroyed");
                }
                mark("initialize");
                advance(permit, Phase::Initialize, Phase::Build, actor, oldSite);
                actor.nodeRef = true;
                ++count.initialized;
                event("initialize");
                visit(hooks, "initialized");
                mark("complete build");
                advance(permit, Phase::Build, Phase::Get, actor, oldSite);
                completeBuild(actor, input);
                ++count.built;
                event("built");
            } else {
                event("reuseBuild");
            }
            visit(hooks, "ready");
            mark("post-build callback");
            if (hooks.afterBuild) hooks.afterBuild();

            mark("get render scene");
            ++count.getters;
            event("get");
            Site &site = hooks.getter();
            mark("getter returned");
            event("got");
            if (!stopped) {
                if ((current->life && current->life != site.old().lifetime) ||
                    actor.model.destination != &site.old()) {
                    stop("receiver");
                } else {
                    current->life = site.old().lifetime;
                    advance(permit, Phase::Get, pending ? Phase::Remove : Phase::Add, actor, &site);
                }
            }

            try {
                if (actor.model.scene) {
                    mark("dispatch old remove");
                    StepProof removal(permit, Phase::Remove, stopped ? nullptr : &site);
                    if (hooks.route == Hooks::Route::Forward) otherForwarder(site, actor, removal);
                    else rendererRemove(site, actor, removal);
                    visit(hooks, "removed");
                    mark("after old remove");
                    if (hooks.afterRemove) hooks.afterRemove();
                }
                StepProof addition(permit, Phase::Add, stopped ? nullptr : &site);
                add(site, actor, &addition);
                visit(hooks, "added");
            } catch (...) {
                interrupt(permit, actor);
                refreshEnd();
                throw;
            }
            refreshEnd();
            mark("setter tail");
            event("tail");
            if (hooks.tail) hooks.tail();
            mark("normal outer return");
            event("returned");
            StepProof completion(permit, Phase::Finish, stopped ? nullptr : &site);
            finish(hooks.returnPath == Hooks::ReturnPath::Normal ? &completion : nullptr, actor, site);
            return receipt;
        } catch (...) {
            interrupt(permit, actor);
            ++count.exceptions;
            event("rethrow");
            throw;
        }
    }

public:
    Text trace, first;
    Counts count;
    Handle last{};
    bool stopped{false};

    Notice assign(Actor &actor, Site *oldSite, const Mesh *mesh, const Hooks &hooks) {
        return execute(actor, oldSite, mesh, true, hooks);
    }

    Notice enable(Actor &actor, const Hooks &hooks) {
        return execute(actor, nullptr, nullptr, false, hooks);
    }

    // Fixture setup and ordinary component removal reuse the signed straight path.
    void seed(Site &site, Actor &actor, const Mesh *mesh) {
        mark("fixture registration");
        require(!current && !stopped && !site.sealed, "open setup", "inactive fixture");
        actor.nodeRef = true;
        completeBuild(actor, mesh);
        auto &old = site.old();
        const size_t start = old.events.size();
        const auto h = site.base.add({&old, old.lifetime, Source::Ordinary}, actor.model);
        ++count.adds;
        oldEvents(site, start);
        if (h.tableId) {
            ++count.touches;
            ++count.candidates;
            ++count.commits;
            ++count.live;
            ++site.registered;
            last = h;
        } else {
            ++count.empty;
        }
    }

    void disable(Site &site, Actor &actor) {
        mark("component disable");
        require(!stopped && !site.sealed && !current, "ordinary disable", "closed or active");
        auto &old = site.old();
        const auto compared = old.comparisons;
        const auto start = old.events.size();
        const auto h = site.base.remove({&old, old.lifetime, Source::Ordinary}, actor.model);
        require(h.tableId && same(last, h), "current H removed", "wrong registration");
        oldEvents(site, start);
        count.touches += 2;
        ++count.removes;
        ++count.originalFind;
        count.originalCompared += static_cast<unsigned>(old.comparisons - compared);
        ++count.revoked;
        --site.registered;
        --count.live;
    }

    void getterRemove(Site &site, Actor &actor) { remove(site, actor, Caller::Getter, nullptr); }

    void unrelatedAdd(Site &site, Actor &actor) {
        mark("undeclared add");
        if (current) stop("interleavedAdd");
        add(site, actor, nullptr);
    }

    void unregisterSite(Site &site) {
        mark("unregister");
        if (site.sealed) return;
        if (current && current->life == site.old().lifetime) {
            event("interrupted");
            stop("sceneDestroyed");
        }
        site.sealed = true;
        ++count.unregistered;
        event("unregister");
        if (!stopped) {
            count.invalidated += site.registered;
            count.live -= site.registered;
        }
    }

    void destroySite(Site &site, Actor &kept) {
        unregisterSite(site);
        mark("legacy batch clear");
        auto &old = site.old();
        const auto start = old.events.size();
        require(old.models.size() == 1 && old.models.front() == &kept.model,
                "one externally retained actor", "unexpected batch");
        auto &m = kept.model;
        const bool present = m.scene == &old;
        m.scene = nullptr;
        old.events += "detach ";
        old.record07(m, false, present);
        m.mesh = nullptr;
        m.proof = Build::NotBuilt;
        m.builtSegments = 0;
        kept.evidence = kept.nodeRef = false;
        old.events += "destroy ";
        old.models.clear();
        old.events += "clear ";
        oldEvents(site, start);
        unregisterSite(site); // idempotent destructor path, before the lifetime ends
        site.alive = false;
    }

    Reply replay(const Notice &notice) const {
        if (notice.record && (notice.status() == Status::Completed || notice.status() == Status::Cancelled))
            return Reply::Stale;
        return Reply::Unproven;
    }

    unsigned operation() const { return current ? current->notice.id() : 0; }
    unsigned lastSerial() const { return serial; }
    const std::optional<Relation> &waiting() const { return pending; }
    bool unconfirmed() const { return current && current->submitted; }

    bool available(Site &site, Handle h) {
        return !stopped && !site.sealed && access(site).contains(h);
    }
    bool replayHandle(Site &site, Handle h, Actor &actor) {
        return !stopped && !site.sealed && access(site).eraseIfOwner(h, &actor.model);
    }
    template <class Inspect>
    auto observe(Site &site, Inspect inspect) {
        const Table &table = access(site);
        return inspect(table, site.base.positions, site.base.classes, site.base.tableId);
    }
    unsigned postStopTouches() const { return stopped ? count.touches - stopTouches : 0; }
    unsigned postStopReads() const { return stopped ? count.reads - stopReads : 0; }
};
} // namespace action

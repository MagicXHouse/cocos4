#pragma once

#include "FakeScene.h"

#include <functional>
#include <optional>
#include <utility>

namespace conflict {
using namespace fake;

inline bool same(Handle a, Handle b) {
    return a.tableId == b.tableId && a.slot == b.slot && a.generation == b.generation;
}

struct Actor {
    Model value;
    bool alive{true};
    bool nodeReference{true};

    Model &get() {
        require(alive, "live model", "access after last reference");
        return value;
    }
};

// Value-only instrumentation shared by all receivers. No registry of models or scenes.
struct Pilot {
    bool stopped{false};
    unsigned depth{0};
    std::string cause;
    std::string trace;
    unsigned candidates{0}, commits{0}, confirmations{0}, active{0}, invalidated{0};
    unsigned insertCalls{0}, jointCalls{0}, removed{0}, seals{0};
    unsigned touches{0}, stopTouches{0}, illegal{0};
    unsigned searches{0}, compared{0}, recoveries{0}, recoveryCompared{0};
    unsigned frame{0};
    Handle lastCandidate{}, lastAttempt{};
    char attemptedOwner{'-'};

    void event(const std::string &name) { trace += name + " "; }

    void stop(const std::string &reason) {
        if (stopped) {
            return;
        }
        stopped = true;
        cause = reason;
        stopTouches = touches;
        invalidated += active + (candidates - commits);
        active = 0;
        event("STOP/" + reason);
    }

    // The outer public operation is the only authorized list mutation.
    struct Entry {
        Pilot &pilot;
        explicit Entry(Pilot &p) : pilot(p) {
            if (pilot.depth++ != 0) {
                pilot.stop("reentry");
            }
        }
        ~Entry() { --pilot.depth; }
    };

    void unexpectedCallback() {
        Entry entry(*this);
        event("untrustedCallback");
    }

    void moveNode(Actor &actor, const Legacy &to) {
        Model &m = actor.get();
        if (m.scene && m.scene != &to) {
            stop("nodeSplit");
        }
        m.destination = &to;
        event("writeN");
    }

    void writeModel(Actor &actor, const Legacy *to) {
        Model &m = actor.get();
        if (m.scene != to) {
            stop("modelSplit");
        }
        m.scene = to;
        event("writeM");
    }

    void destroyGeometry(Actor &actor) {
        Model &m = actor.get();
        if (m.scene) {
            stop("geometry");
        }
        m.mesh = nullptr;
        m.builtSegments = 0;
        m.proof = Build::NotBuilt;
        actor.nodeReference = false;
        event("destroyGeometry");
    }
};

struct Notice {
    char address;
    uint64_t lifetime;
    unsigned completed;
};
enum class Delivery { Stale, Unproven };
enum class PositionWrite { Normal, FailOnce };

class Scene {
public:
    Pilot &pilot;
    const char address;
    Legacy old;
    unsigned warnings{0}, clears{0}, destroys{0};
    bool locallyClosed{false};
    unsigned localCloseTouches{0};

    Scene(Pilot &p, char key, uint64_t life) : pilot(p), address(key), old(life) {
        if (enabled()) {
            storage.emplace();
        }
    }

    bool enabled() const { return !pilot.stopped && !locallyClosed; }
    bool allocated() const { return storage.has_value(); }

    bool available(Handle h) {
        return enabled() && access().contains(h);
    }

    // This is only an isolated container request. It has no legacy side effects.
    bool isolated(Handle h, Actor &owner) {
        return enabled() && access().eraseIfOwner(h, &owner.get());
    }

    template <class Observer>
    auto observe(Observer observer) {
        const Table &t = access();
        return observer(t, positions, kinds, tableId);
    }

    Notice completion() const { return {address, old.lifetime, finished}; }
    Delivery notify(Notice notice) {
        if (notice.address == address && notice.completed &&
            (notice.lifetime < old.lifetime ||
             (notice.lifetime == old.lifetime && notice.completed <= finished))) {
            pilot.event("Stale");
            return Delivery::Stale;
        }
        return Delivery::Unproven;
    }

    // A position-write fault is consumed only after a successful real insertion.
    PositionWrite nextWrite{PositionWrite::Normal};

    Handle add(Actor &actor, Source origin = Source::Ordinary) {
        Pilot::Entry outer(pilot);
        Model &m = actor.get();
        const bool ordinary = origin == Source::Ordinary && m.source == origin && m.mesh &&
                              m.proof == Build::Completed && m.builtSegments &&
                              m.builtSegments == m.mesh->segments;
        const bool terrain = origin == Source::Terrain && m.source == origin;
        if (!pilot.stopped) {
            if (locallyClosed) {
                pilot.stop("closedScene");
            } else if (!ordinary && !terrain) {
                pilot.stop("source");
            } else if (m.scene) {
                pilot.stop(m.scene == &old ? "duplicate" : "otherOwner");
            } else if (m.destination != &old) {
                pilot.stop("destination");
            }
        }

        const size_t tail = old.models.size();
        old.add(m);
        flush();
        if (!enabled()) {
            return {};
        }
        if (old.models.size() != tail + 1 || old.models.back() != &m ||
            m.scene != &old || m.destination != &old || positions.size() != tail || kinds.size() != tail) {
            pilot.stop("postAdd");
            return {};
        }
        if (terrain) {
            positions.emplace_back();
            kinds.push_back(Kind::Excluded);
            pilot.event("excluded");
            return {};
        }
        ++pilot.insertCalls;
        pilot.event("insert");
        const auto h = access().insert(&m);
        if (!h.tableId) {
            pilot.stop("insert");
            return {};
        }
        ++pilot.candidates;
        pilot.lastCandidate = h;
        pilot.event("candidate");
        if (std::exchange(nextWrite, PositionWrite::Normal) == PositionWrite::FailOnce) {
            pilot.stop("position");
            return {};
        }
        if (tableId && tableId != h.tableId) {
            pilot.stop("tableId");
            return {};
        }
        tableId = h.tableId;
        positions.push_back({h.slot, h.generation});
        kinds.push_back(Kind::Target);
        ++registered;
        ++pilot.active;
        ++pilot.commits;
        pilot.event("commit");
        return h;
    }

    // Separate outer success from the scene's candidate and joint commit.
    Handle attach(Actor &actor, Source origin = Source::Ordinary) {
        const Handle committed = add(actor, origin);
        if (enabled() && committed.tableId) {
            ++pilot.confirmations;
            pilot.event("confirmed");
            return committed;
        }
        return {};
    }

    void copyPosition(size_t from, size_t to) {
        require(enabled(), "open scene for injection", "closed scene");
        positions.at(to) = positions.at(from);
    }

    bool remove(Actor &actor, const std::function<void()> &duringCleanup = {}, bool lastReference = false) {
        Pilot::Entry outer(pilot);
        Model *const requested = &actor.get();
        size_t index = originalFind(requested);
        if (index == old.models.size()) {
            ++warnings;
            pilot.event("warnMiss");
            return false;
        }
        const auto life = old.lifetime;
        Handle before{};
        if (enabled()) {
            before = inspect(index, requested, life);
        }
        old.cleanup();
        flush();
        if (duringCleanup) {
            pilot.event("call");
            duringCleanup();
            pilot.event("return");
            if (enabled()) {
                ++pilot.searches;
                index = search(requested, pilot.compared);
                pilot.event("recheck");
                const Handle now = inspect(index, requested, life);
                if (!same(before, now)) {
                    pilot.stop("identityChanged");
                }
            } else {
                // Re-establish the original request by object, without touching the adapter.
                ++pilot.recoveries;
                index = search(requested, pilot.recoveryCompared);
                pilot.event("recover");
            }
        }
        require(index < old.models.size() && old.models[index] == requested,
                "current legacy member", "legacy recovery failed");
        if (enabled() && before.tableId) {
            Model *owner = old.models[index];
            pilot.lastAttempt = before;
            pilot.attemptedOwner = owner->role;
            ++pilot.jointCalls;
            pilot.event("joint");
            if (!access().eraseIfOwner(before, owner)) {
                pilot.stop("jointRejected");
            } else {
                ++pilot.removed;
                --registered;
                --pilot.active;
                positions[index] = {};
                pilot.event("revoked");
                pilot.event("invalidate");
            }
        }
        if (lastReference) {
            eraseLast(index, actor);
        } else {
            old.detachAndErase(index);
            flush();
        }
        // From the erase boundary onward, only scene state and saved values are used.
        if (enabled()) {
            positions.erase(positions.begin() + index);
            kinds.erase(kinds.begin() + index);
            ++finished;
            pilot.event("shift");
        }
        return true;
    }

    void unregisterScene() {
        if (locallyClosed || pilot.stopped) {
            return;
        }
        locallyClosed = true;
        localCloseTouches = touches;
        ++pilot.seals;
        pilot.invalidated += registered;
        pilot.active -= registered;
        pilot.event("seal");
        // The gate invalidates every locator. Storage lives until scope exit.
    }

    void destroyEmptyScene() {
        require(old.models.empty(), "already empty legacy scene", "unexpected members during clean destroy");
        unregisterScene();
        pilot.event("destroyScene");
    }

    void batch() {
        unregisterScene();
        ++clears;
        for (Model *m : old.models) {
            const bool present = m->scene == &old;
            m->scene = nullptr;
            old.events += "detach ";
            old.record07(*m, false, present);
            m->mesh = nullptr;
            m->builtSegments = 0;
            m->proof = Build::NotBuilt;
            ++destroys;
            old.events += "destroy ";
        }
        old.models.clear();
        old.events += "clear ";
        flush();
    }

    unsigned touchCount() const { return touches; }

private:
    std::optional<Table> storage;
    uint64_t tableId{0};
    std::vector<Locator> positions;
    std::vector<Kind> kinds;
    unsigned registered{0}, touches{0}, finished{0};
    size_t flushed{0};

    Table &access() {
        if (!enabled() || !storage) {
            ++pilot.illegal;
            require(false, "open storage", "access after closure");
        }
        ++touches;
        ++pilot.touches;
        return *storage;
    }

    void flush() {
        pilot.trace += old.events.substr(flushed);
        flushed = old.events.size();
    }

    size_t originalFind(const Model *model) {
        ++old.removes;
        ++old.finds;
        old.events += "find ";
        flush();
        return search(model, old.comparisons);
    }

    template <class Counter>
    size_t search(const Model *model, Counter &comparisons) const {
        size_t i = 0;
        for (const auto *member : old.models) {
            ++comparisons;
            if (member == model) {
                break;
            }
            ++i;
        }
        return i;
    }

    Handle inspect(size_t index, const Model *model, uint64_t life) {
        if (life != old.lifetime || index >= old.models.size() || old.models[index] != model ||
            model->scene != &old || model->destination != &old ||
            positions.size() != old.models.size() || kinds.size() != old.models.size()) {
            pilot.stop("positionChanged");
            return {};
        }
        const auto p = positions[index];
        if (model->source == Source::Terrain && kinds[index] == Kind::Excluded &&
            p.slot == UINT32_MAX && p.generation == 0) {
            return {};
        }
        const Handle h{tableId, p.slot, p.generation};
        if (kinds[index] != Kind::Target || !access().contains(h)) {
            pilot.stop("badLocator");
            return {};
        }
        // Owner equality is checked atomically by eraseIfOwner, not inferred from contains.
        return h;
    }

    void eraseLast(size_t index, Actor &actor) {
        Model &model = actor.get();
        const bool present = model.scene == &old;
        model.scene = nullptr;
        old.events += "detach ";
        old.record07(model, false, present);
        old.shifted += old.models.size() - index - 1;
        old.events += "erase ";
        actor.alive = false;
        old.models.erase(old.models.begin() + index);
        flush();
        pilot.event("lastReference");
    }
};

} // namespace conflict

#include "FakeScene.h"

#include <array>
#include <cstdlib>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string_view>

// Independent scripts. Each row describes the state AFTER the operation.
// X = Terrain, N = trusted null, Z = proven zero. T = Target.
// Ids are logical registrations local to a script. A dash means no locator.
// Free slots are listed as slot/generation pairs, head first. No global table id is assumed.
namespace {
using namespace fake;
using View = std::string_view;

struct Step {
    View op, list, classes, ids, dead, rows, slots, generations, freeChain;
    uint64_t version;
    size_t comparisons, shifted; // This operation only, for the original ordered list.
};

constexpr Step EMPTY{"start", "", "", "", "", "", "", "", "", 1, 0, 0};

constexpr Step G1[] = {
    {"+X", "X",   "X",   "-",   "",   "",   "",   "",   "",     1, 0, 0},
    {"+A", "XA",  "XT",  "-1",  "",   "A",  "0",  "1",  "",     2, 0, 0},
    {"+B", "XAB", "XTT", "-12", "",   "AB", "01", "11", "",     3, 0, 0},
    {"hideA","XAB","XTT","-12", "",   "AB", "01", "11", "",     3, 0, 0},
    {"-A", "XB",  "XT",  "-2",  "1",  "B",  "1",  "1",  "02",   4, 2, 1},
    {"-B", "X",   "X",   "-",   "12", "",   "",   "",   "1202", 5, 2, 0},
    {"+A", "XA",  "XT",  "-3",  "12", "A",  "1",  "2",  "02",   6, 0, 0},
};

constexpr Step G2[] = {
    {"+A", "A",   "T",   "1",   "",   "A",   "0",   "1",   "",   2, 0, 0},
    {"+B", "AB",  "TT",  "12",  "",   "AB",  "01",  "11",  "",   3, 0, 0},
    {"-B", "A",   "T",   "1",   "2",  "A",   "0",   "1",   "12", 4, 2, 0},
    {"+D", "AD",  "TT",  "13",  "2",  "AD",  "01",  "12",  "",   5, 0, 0},
    {"?2", "AD",  "TT",  "13",  "2",  "AD",  "01",  "12",  "",   5, 0, 0},
    {"+E", "ADE", "TTT", "134", "2",  "ADE", "012", "121", "",   6, 0, 0},
    {"-D", "AE",  "TT",  "14",  "23", "AE",  "02",  "11",  "13", 7, 2, 1},
    {"?2", "AE",  "TT",  "14",  "23", "AE",  "02",  "11",  "13", 7, 0, 0},
    {"?3", "AE",  "TT",  "14",  "23", "AE",  "02",  "11",  "13", 7, 0, 0},
};

constexpr Step G3[] = {
    {"+A",  "A",     "T",     "1",     "",  "A",    "0",    "1",    "",   2, 0, 0},
    {"+X",  "AX",    "TX",    "1-",    "",  "A",    "0",    "1",    "",   2, 0, 0},
    {"+B",  "AXB",   "TXT",   "1-2",   "",  "AB",   "01",   "11",   "",   3, 0, 0},
    {"+C",  "AXBC",  "TXTT",  "1-23",  "",  "ABC",  "012",  "111",  "",   4, 0, 0},
    {"+D",  "AXBCD", "TXTTT", "1-234", "",  "ABCD", "0123", "1111", "",   5, 0, 0},
    {"-B",  "AXCD",  "TXTT",  "1-34",  "2", "ADC",  "032",  "111",  "12", 6, 3, 2},
    {"+E",  "AXCDE", "TXTTT", "1-345", "2", "ADCE", "0321", "1112", "",   7, 0, 0},
    {"?2",  "AXCDE", "TXTTT", "1-345", "2", "ADCE", "0321", "1112", "",   7, 0, 0},
    {"!3D", "AXCDE", "TXTTT", "1-345", "2", "ADCE", "0321", "1112", "",   7, 0, 0},
};

constexpr Step G4X[] = {
    {"+X", "X",  "X",  "-",  "",  "",  "",  "",  "",   1, 0, 0},
    {"+A", "XA", "XT", "-1", "",  "A", "0", "1", "",   2, 0, 0},
    {"-X", "A",  "T",  "1",  "",  "A", "0", "1", "",   2, 1, 1},
    {"-A", "",   "",   "",   "1", "",  "",  "",  "02", 3, 1, 0},
};
constexpr Step G4N[] = {
    {"+N", "N",  "N",  "-",  "",  "",  "",  "",  "",   1, 0, 0},
    {"+A", "NA", "NT", "-1", "",  "A", "0", "1", "",   2, 0, 0},
    {"-N", "A",  "T",  "1",  "",  "A", "0", "1", "",   2, 1, 1},
    {"-A", "",   "",   "",   "1", "",  "",  "",  "02", 3, 1, 0},
};
constexpr Step G4Z[] = {
    {"+Z", "Z",  "Z",  "-",  "",  "",  "",  "",  "",   1, 0, 0},
    {"+A", "ZA", "ZT", "-1", "",  "A", "0", "1", "",   2, 0, 0},
    {"-Z", "A",  "T",  "1",  "",  "A", "0", "1", "",   2, 1, 1},
    {"-A", "",   "",   "",   "1", "",  "",  "",  "02", 3, 1, 0},
};

constexpr Step G5[] = {
    {"+M", "M", "T", "1", "",   "M", "0", "1", "",   2, 0, 0},
    {"-M", "",  "",  "",  "1",  "",  "",  "",  "02", 3, 1, 0},
    {"+M", "M", "T", "2", "1",  "M", "0", "2", "",   4, 0, 0},
    {"?1", "M", "T", "2", "1",  "M", "0", "2", "",   4, 0, 0},
    {"-M", "",  "",  "",  "12", "",  "",  "",  "03", 5, 1, 0},
};
} // namespace

namespace fake {
std::string context;

[[noreturn]] void fail(const std::string &field, const std::string &expected, const std::string &actual) {
    std::cerr << "FAIL " << context << " field=" << field << " expected=[" << expected
              << "] actual=[" << actual << "]\n";
    std::exit(EXIT_FAILURE);
}

void require(bool condition, const char *expected, const char *actual) {
    if (!condition) {
        fail("precondition", expected, actual);
    }
}

template <class T, class U>
void expect(const std::string &field, const T &expected, const U &actual) {
    if (!(expected == actual)) {
        std::ostringstream left, right;
        left << expected;
        right << actual;
        fail(field, left.str(), right.str());
    }
}
} // namespace fake

namespace {
std::string identity(Handle h) {
    return std::to_string(h.tableId) + "/" + std::to_string(h.slot) + "/" + std::to_string(h.generation);
}

View kindName(Kind kind) {
    switch (kind) {
        case Kind::Target: return "Target";
        case Kind::Excluded: return "Excluded";
        case Kind::EmptyNull: return "EmptyNull";
        case Kind::EmptyZero: return "EmptyZero";
    }
    return "Unknown";
}

View expectedName(char code) {
    switch (code) {
        case 'T': return "Target";
        case 'X': return "Excluded";
        case 'N': return "EmptyNull";
        case 'Z': return "EmptyZero";
        default: fail("script classification", "T/X/N/Z", std::string(1, code));
    }
}

uint32_t number(char digit) {
    require(digit >= '0' && digit <= '9', "one script digit", "invalid number");
    return static_cast<uint32_t>(digit - '0');
}

// Fixed storage outlives the scene. The observer identifies addresses using
// the input fixture, never using the adapter's lists or the table's row order.
struct Actors {
    static constexpr View ROLES = "ABCDEXNZM";
    const Mesh shared{2, 3, false};
    const Mesh ordinary{1, 1, false};
    const Mesh zero{0, 0, true};
    std::array<Model, ROLES.size()> items{{
        {'A', Source::Ordinary, &shared, Build::Completed, 2, nullptr},
        {'B', Source::Ordinary, &shared, Build::Completed, 2, nullptr},
        {'C', Source::Ordinary, &ordinary, Build::Completed, 1, nullptr},
        {'D', Source::Ordinary, &ordinary, Build::Completed, 1, nullptr},
        {'E', Source::Ordinary, &ordinary, Build::Completed, 1, nullptr},
        {'X', Source::Terrain, nullptr, Build::NotBuilt, 0, nullptr},
        {'N', Source::Ordinary, nullptr, Build::TrustedNull, 0, nullptr},
        {'Z', Source::Ordinary, &zero, Build::Completed, 0, nullptr},
        {'M', Source::Ordinary, &ordinary, Build::Completed, 1, nullptr},
    }};

    Model &operator[](char role) {
        const auto i = ROLES.find(role);
        require(i != View::npos, "declared actor", "unknown role");
        return items[i];
    }

    char role(const void *address) const {
        for (size_t i = 0; i < items.size(); ++i) {
            if (address == &items[i]) {
                return ROLES[i];
            }
        }
        fail("owner", "fixture model address", "unrecognized address");
    }
};

struct Registration {
    char role;
    Handle h;
};

// Only the first physical table id comes from insert. Logical ids, owners,
// slots and generations are specified by each script before any calls.
struct Ledger {
    uint64_t tau{0};
    std::vector<Registration> issued;

    const Registration &get(char id) const {
        const auto n = number(id);
        require(n > 0 && n <= issued.size(), "issued logical id", "missing registration");
        return issued[n - 1];
    }

    void seal(const Step &step, Handle h) {
        const char role = step.op[1];
        const auto row = step.rows.find(role);
        require(row != View::npos, "new registration in script", "missing row");
        expect("next H", issued.size() + 1, number(step.ids.back()));
        require(h.tableId != 0, "valid first table id", "zero table id");
        if (issued.empty()) {
            tau = h.tableId;
        }
        for (const auto &previous : issued) {
            if (identity(previous.h) == identity(h)) {
                fail("new registration", "unique full handle", identity(h));
            }
        }
        const Handle expected{tau, number(step.slots[row]), number(step.generations[row])};
        expect("new handle", identity(expected), identity(h));
        issued.push_back({role, h});
    }
};

struct Rows {
    std::string owners, slots, generations, freeChain;
    uint64_t id, version;
};
} // namespace

// Read-only observer in this executable only. The simulator never calls it.
namespace cc::scene {
struct InstanceTableTest {
    static Rows inspect(const Table &t, const Actors &actors) {
        require(t.isUsable() && !t.isBusy(), "usable writable table", "unusable or busy");
        expect("batch", 0U, t._batch);
        const auto count = t._rowToSlot.size();
        expect("owner count", count, t._owners.size());
        expect("bounds count", count, t._bounds.size());
        expect("layer count", count, t._layers.size());
        expect("visibility count", count, t._visFlags.size());
        expect("state count", count, t._states.size());
        Rows out{{}, {}, {}, {}, t._tableId, t._structureVersion};
        std::vector<bool> seen(t._slots.size());
        for (size_t row = 0; row < count; ++row) {
            const auto index = t._rowToSlot[row];
            require(index < seen.size() && !seen[index], "distinct live slot", "bad row mapping");
            seen[index] = true;
            const auto &slot = t._slots[index];
            expect("slot.row", row, slot.row);
            expect("slot.nextFree", UINT32_MAX, slot.nextFree);
            out.owners += actors.role(t._owners[row]);
            out.slots += std::to_string(index);
            out.generations += std::to_string(slot.generation);
            // No successful writes or preparations in 3a. All rows start unfilled.
            const auto &b = t._bounds[row];
            for (float v : {b.centerX, b.centerY, b.centerZ, b.halfX, b.halfY, b.halfZ}) {
                expect("unfilled bounds", 0.F, v);
            }
            expect("unfilled layer", 0U, t._layers[row]);
            expect("unfilled visibility", 0U, t._visFlags[row]);
            expect("unfilled state", 0U, static_cast<unsigned>(t._states[row]));
        }
        for (auto i = t._freeHead; i != UINT32_MAX; i = t._slots[i].nextFree) {
            require(i < seen.size() && !seen[i], "unique free slot", "cycle, occupied or invalid slot");
            seen[i] = true;
            expect("free row", UINT32_MAX, t._slots[i].row);
            out.freeChain += std::to_string(i) + std::to_string(t._slots[i].generation);
        }
        expect("unaccounted slots", 0, std::count(seen.begin(), seen.end(), false));
        return out;
    }

    // Include every slot link, column value and allocation, even if the
    // logical row count did not change. Serialize fields, never struct padding.
    static std::string snapshot(const Table &t) {
        std::ostringstream s;
        s << t._tableId << '/' << t._structureVersion << '/' << t._batch << '/'
          << static_cast<unsigned>(t._phase) << '/' << t._freeHead << std::hexfloat;
        const auto storage = [&s](const auto &v) {
            s << '|' << static_cast<const void *>(v.data()) << ':' << v.size() << ':' << v.capacity();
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
        const auto column = [&](const auto &values) {
            storage(values);
            for (auto value : values) {
                s << ' ' << static_cast<uint32_t>(value);
            }
        };
        column(t._rowToSlot);
        column(t._layers);
        column(t._visFlags);
        column(t._states);
        return s.str();
    }
};
} // namespace cc::scene

namespace {
using Observer = cc::scene::InstanceTableTest;

std::string snapshot(const FakeScene &scene) {
    const auto &old = scene.old;
    std::ostringstream s;
    s << Observer::snapshot(scene.table) << "|shared=" << scene.tableId;
    s << "|models=" << old.models.data() << '/' << old.models.capacity();
    for (const Model *m : old.models) {
        s << ' ' << m << '/' << m->scene << '/' << m->visible;
    }
    s << "|locators=" << scene.positions.data() << '/' << scene.positions.capacity();
    for (const auto &p : scene.positions) {
        s << ' ' << p.slot << '/' << p.generation;
    }
    s << "|classes=" << scene.classes.data() << '/' << scene.classes.capacity();
    for (Kind kind : scene.classes) {
        s << ' ' << static_cast<unsigned>(kind);
    }
    s << "|calls=" << old.events << '|' << old.adds << '/' << old.removes << '/' << old.finds << '/'
      << old.comparisons << '/' << old.shifted << '/' << scene.inserts << '/' << scene.revokes
      << '/' << scene.positionMoves << '/' << scene.classMoves;
    return s.str();
}

struct Trial {
    Actors actors;
    FakeScene scene;
    const uint64_t lifetime;
    Ledger ledger;
    size_t adds{0}, removes{0}, comparisons{0}, moved{0}, probes{0};
    std::string expectedEvents;
    bool visibleA{true};

    explicit Trial(uint64_t life) : scene(life), lifetime(life) {
        for (auto &model : actors.items) {
            model.destination = &scene.old;
        }
        require(actors['A'].mesh == actors['B'].mesh && actors['A'].builtSegments == 2 &&
                    actors['A'].mesh->passes > 1,
                "shared mesh with two segments and multiple passes", "invalid fixture");
    }

    // Isolated table probes. The full sealed handle is forwarded unchanged,
    // even when the same pointer is live again. No legacy operation is run.
    void probe(const Step &step) {
        const auto &entry = ledger.get(step.op[1]);
        auto &table = scene.table;
        const Handle h = entry.h;
        const auto reject = [&](const char *name, auto operation) {
            const auto before = snapshot(scene);
            const std::string label = std::string(name) + " " + identity(h);
            expect(label + " accepted", false, operation());
            expect(label + " state", before, snapshot(scene));
            ++probes;
            std::cout << "  " << context << " reject=" << label << " snapshot=unchanged\n";
        };
        if (step.op[0] == '!') {
            require(step.dead.find(step.op[1]) == View::npos && entry.role != step.op[2],
                    "live registration and different owner", "wrong probe");
            reject("eraseIfOwner(wrong)", [&] { return table.eraseIfOwner(h, &actors[step.op[2]]); });
            return;
        }
        require(step.dead.find(step.op[1]) != View::npos, "dead registration", "live replay");
        reject("eraseIfOwner(stale)", [&] { return table.eraseIfOwner(h, &actors[entry.role]); });
        reject("contains", [&] { return table.contains(h); });
        reject("write", [&] { return table.write(h, {{1, 2, 3, 4, 5, 6}, 99, 123, Table::Enabled}); });
        reject("erase", [&] { return table.erase(h); });
    }

    void act(const Step &step, const Step &prior) {
        const char op = step.op.front();
        if (op == '?' || op == '!') {
            probe(step);
            return;
        }
        if (step.op == "hideA") {
            actors['A'].visible = false;
            visibleA = false;
            return;
        }
        const char role = step.op[1];
        const Call call{&scene.old, lifetime, role == 'X' ? Source::Terrain : Source::Ordinary};
        comparisons += step.comparisons;
        moved += step.shifted;
        if (op == '+') {
            ++adds;
            const bool target = step.ids.back() != '-';
            expectedEvents += std::string("attach append 07+") + role + ":absent branchDone ";
            expectedEvents += target ? "insert commit " : "commit ";
            const Handle result = scene.add(call, actors[role]);
            if (target) {
                ledger.seal(step, result);
            } else {
                expect("non-target add", identity({}), identity(result));
            }
            return;
        }
        require(op == '-', "declared operation", "unknown operation");
        ++removes;
        const auto position = prior.list.find(role);
        require(position != View::npos, "old member in script", "invalid script removal");
        const char id = prior.ids[position];
        const Handle expected = id == '-' ? Handle{} : ledger.get(id).h;
        expectedEvents += "find lodCleanup ";
        if (id != '-') {
            expectedEvents += "revoke invalidate ";
        }
        expectedEvents += std::string("detach 07-") + role + ":present erase shift ";
        const Handle removed = scene.remove(call, actors[role]);
        expect("handle sent for removal", identity(expected), identity(removed));
    }

    void verify(const Step &step, size_t eventStart) const {
        const auto &old = scene.old;
        expect("event order and multiplicity", expectedEvents, old.events);
        expect("old adds", adds, old.adds);
        expect("old removes", removes, old.removes);
        expect("original finds", removes, old.finds);
        expect("original comparisons", comparisons, old.comparisons);
        expect("old list shifts", moved, old.shifted);
        expect("position shifts", moved, scene.positionMoves);
        expect("classification shifts", moved, scene.classMoves);
        expect("insert calls", ledger.issued.size(), scene.inserts);
        expect("joint removals", step.dead.size(), scene.revokes);
        expect("old list length", step.list.size(), old.models.size());
        expect("locator length", step.list.size(), scene.positions.size());
        expect("class length", step.list.size(), scene.classes.size());
        expect("shared table id", ledger.tau, scene.tableId);

        std::string list;
        std::ostringstream locators, kinds;
        for (size_t i = 0; i < old.models.size(); ++i) {
            const auto *model = old.models[i];
            const char role = actors.role(model);
            list += role;
            const std::string at = "position " + std::to_string(i) + " ";
            expect(at + "model", step.list[i], role);
            expect(at + "scene", &old, model->scene);
            expect(at + "visibility", role != 'A' || visibleA, model->visible);
            const auto kind = kindName(scene.classes[i]);
            expect(at + "class", expectedName(step.classes[i]), kind);
            const Locator p = scene.positions[i];
            if (i != 0) {
                locators << ',';
                kinds << ',';
            }
            kinds << kind;
            if (step.ids[i] == '-') {
                expect(at + "empty slot", UINT32_MAX, p.slot);
                expect(at + "empty generation", 0U, p.generation);
                locators << '-';
                continue;
            }
            const auto &issued = ledger.get(step.ids[i]);
            const Handle reconstructed{scene.tableId, p.slot, p.generation};
            expect(at + "registration owner", issued.role, role);
            expect(at + "full locator", identity(issued.h), identity(reconstructed));
            expect(at + "locator resolves", true, scene.table.contains(reconstructed));
            locators << 'H' << step.ids[i] << '(' << p.slot << '/' << p.generation << ')';
        }
        expect("old order", step.list, list);

        std::string dead;
        for (size_t i = 0; i < ledger.issued.size(); ++i) {
            const char id = static_cast<char>('1' + i);
            const bool live = scene.table.contains(ledger.issued[i].h);
            if (!live) {
                dead += id;
            }
            expect(std::string("H") + id + " in list", step.ids.find(id) != View::npos, live);
        }
        expect("dead registrations", step.dead, dead);

        const auto actual = Observer::inspect(scene.table, actors);
        if (ledger.tau != 0) {
            expect("physical table id", ledger.tau, actual.id);
        }
        expect("structure version", step.version, actual.version);
        expect("dense owners", step.rows, actual.owners);
        expect("row to slot", step.slots, actual.slots);
        expect("row generations", step.generations, actual.generations);
        expect("free link order and generations", step.freeChain, actual.freeChain);

        std::cout << context << " list=[" << list << "] loc=[" << locators.str() << "] class=[" << kinds.str()
                  << "] rows=[" << actual.owners << "] slots=[" << actual.slots << "] gens=[" << actual.generations
                  << "] dead=[" << dead << "] free=[" << actual.freeChain << "] tau=" << scene.tableId
                  << " v=" << actual.version << " calls(+/-)=" << old.adds << '/' << old.removes
                  << " insert/revoke=" << scene.inserts << '/' << scene.revokes
                  << " find/compare/move=" << old.finds << '/' << old.comparisons << '/' << old.shifted
                  << " events=[" << old.events.substr(eventStart) << "]\n";
    }
};

template <size_t N>
void run(const std::string &group, uint64_t lifetime, const Step (&script)[N], size_t expectedProbes) {
    context = group + " step=0 start";
    Trial trial(lifetime);
    trial.verify(EMPTY, 0);
    for (size_t i = 0; i < N; ++i) {
        const Step &step = script[i];
        context = group + " step=" + std::to_string(i + 1) + " " + std::string(step.op);
        const auto eventStart = trial.scene.old.events.size();
        trial.act(step, i == 0 ? EMPTY : script[i - 1]);
        trial.verify(step, eventStart);
    }
    expect("isolated rejection count", expectedProbes, trial.probes);
    std::cout << "PASS " << group << " steps=" << N << " probes=" << trial.probes << '\n';
}
} // namespace

int main() {
    run("G1", 1, G1, 0);
    run("G2", 2, G2, 12);
    run("G3", 3, G3, 5);
    run("G4-X", 4, G4X, 0);
    run("G4-N", 5, G4N, 0);
    run("G4-Z", 6, G4Z, 0);
    run("G5", 7, G5, 4);
    std::cout << "PASS groups=5 scenes=7 isolatedRejections=21\n";
    return 0;
}

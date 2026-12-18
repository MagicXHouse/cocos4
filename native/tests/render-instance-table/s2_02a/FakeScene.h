#pragma once

#include "scene/instance-table/InstanceTable.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fake {

using Table = cc::scene::InstanceTable;
using Handle = Table::Handle;

// Supplied by the standalone test. All checks stay active under NDEBUG.
void require(bool condition, const char *expected, const char *actual);

enum class Source { Ordinary, Terrain, Unknown };
enum class Build { Completed, TrustedNull, NotBuilt };
enum class Kind : uint8_t { Target, Excluded, EmptyNull, EmptyZero };

struct Locator {
    uint32_t slot{UINT32_MAX};
    uint32_t generation{0};
};

struct Mesh {
    unsigned segments;
    unsigned passes;
    bool zeroAllowed;
};

struct Legacy;
struct Model {
    char role;
    Source source;
    const Mesh *mesh;
    Build proof;
    unsigned builtSegments;
    const Legacy *destination;
    const Legacy *scene{nullptr};
    bool visible{true};
};

// The issuer supplies the intended receiver and lifetime independently of Model.scene.
struct Call {
    const Legacy *receiver;
    uint64_t lifetime;
    Source source;
};

// Straight-line legacy behavior, with the octree off. Names in the trace are
// value records. No lookup or extra object reference is kept for verification.
struct Legacy {
    explicit Legacy(uint64_t life) : lifetime(life) {}

    const uint64_t lifetime;
    std::vector<Model *> models;
    std::string events;
    size_t adds{0}, removes{0}, finds{0}, comparisons{0}, shifted{0};

    void record07(const Model &model, bool adding, bool wasPresent) {
        events += adding ? "07+" : "07-";
        events += model.role;
        events += wasPresent ? ":present " : ":absent ";
    }

    void add(Model &model) {
        ++adds;
        const bool wasPresent = model.scene == this;
        model.scene = this;
        events += "attach ";
        models.push_back(&model);
        events += "append ";
        record07(model, true, wasPresent);
        events += "branchDone ";
    }

    size_t findForRemoval(const Model &model) {
        ++removes;
        ++finds;
        events += "find ";
        const auto it = std::find_if(models.begin(), models.end(), [&](const Model *candidate) {
            ++comparisons;
            return candidate == &model;
        });
        require(it != models.end(), "member found", "missing member");
        return static_cast<size_t>(it - models.begin());
    }

    void cleanup() { events += "lodCleanup "; }

    void detachAndErase(size_t index) {
        Model &model = *models[index];
        const bool wasPresent = model.scene == this;
        model.scene = nullptr;
        events += "detach ";
        record07(model, false, wasPresent);
        shifted += models.size() - index - 1;
        events += "erase ";
        models.erase(models.begin() + index);
    }
};

// The adapter uses only public InstanceTable operations. Full handles returned
// to the caller are not retained here. Position data is valid only in old order.
struct FakeScene {
    explicit FakeScene(uint64_t lifetime) : old(lifetime) {}

    Legacy old;
    Table table;
    uint64_t tableId{0};
    std::vector<Locator> positions;
    std::vector<Kind> classes;
    size_t inserts{0}, revokes{0}, positionMoves{0}, classMoves{0};

    Handle add(const Call &call, Model &model) {
        checkReceiver(call, model);
        require(model.scene == nullptr, "unattached model", "already attached");
        const Kind kind = classify(call, model);
        const size_t tail = old.models.size();
        checkLengths();
        old.add(model);
        checkReceiver(call, model);
        require(model.scene == &old && old.models.size() == tail + 1 && old.models.back() == &model,
                "new tail owned by receiver", "add postcondition failed");

        Handle h{};
        if (kind == Kind::Target) {
            ++inserts;
            old.events += "insert ";
            h = table.insert(&model);
            require(h.tableId && h.slot != UINT32_MAX && h.generation, "valid insertion", "invalid handle");
            if (tableId == 0) {
                tableId = h.tableId;
            }
            require(tableId == h.tableId, "same table lifetime", "changed table id");
        }
        positions.push_back({h.slot, h.generation});
        classes.push_back(kind);
        old.events += "commit ";
        return h;
    }

    Handle remove(const Call &call, Model &model) {
        const size_t index = old.findForRemoval(model);
        checkLengths();
        checkReceiver(call, model);
        Model *const oldOwner = old.models[index];
        require(oldOwner == &model && oldOwner->scene == &old, "original member and receiver", "owner mismatch");
        const Kind kind = classify(call, *oldOwner);
        require(classes[index] == kind, "matching classification", "class mismatch");
        const Locator p = positions[index];
        Handle h{};
        if (kind == Kind::Target) {
            h = {tableId, p.slot, p.generation};
            require(table.contains(h), "live full handle before cleanup", "invalid registration");
        } else {
            require(p.slot == UINT32_MAX && p.generation == 0, "empty locator", "unexpected registration");
        }

        old.cleanup(); // No callback and no structural mutation in this fixture.
        if (kind == Kind::Target) {
            ++revokes;
            old.events += "revoke ";
            require(table.eraseIfOwner(h, oldOwner), "successful joint removal", "required removal rejected");
            positions[index] = {};
            old.events += "invalidate ";
        }
        old.detachAndErase(index);
        // From here on use only scene storage and saved values.
        positionMoves += positions.size() - index - 1;
        positions.erase(positions.begin() + index);
        classMoves += classes.size() - index - 1;
        classes.erase(classes.begin() + index);
        old.events += "shift ";
        return h;
    }

private:
    void checkLengths() const {
        require(old.models.size() == positions.size() && old.models.size() == classes.size(),
                "aligned lengths", "list/position/class length mismatch");
    }

    void checkReceiver(const Call &call, const Model &model) const {
        require(call.receiver == &old && call.lifetime == old.lifetime && model.destination == &old,
                "intended live scene", "receiver or lifetime mismatch");
        require(call.source != Source::Unknown && call.source == model.source,
                "trusted source", "out of scope: missing or conflicting source");
    }

    static Kind classify(const Call &call, const Model &model) {
        if (call.source == Source::Terrain) {
            return Kind::Excluded;
        }
        require(call.source == Source::Ordinary, "ordinary entry", "out of scope: unsupported entry");
        if (model.mesh == nullptr) {
            require(model.proof == Build::TrustedNull && model.builtSegments == 0,
                    "trusted null with no geometry", "out of scope: unproven null");
            return Kind::EmptyNull;
        }
        require(model.proof == Build::Completed && model.mesh->segments == model.builtSegments,
                "completed matching geometry", "out of scope: unproven build");
        if (model.builtSegments == 0) {
            require(model.mesh->zeroAllowed, "explicit legal zero", "out of scope: unexplained empty geometry");
            return Kind::EmptyZero;
        }
        return Kind::Target;
    }
};

static_assert(sizeof(Locator) == 8 && sizeof(Kind) == 1);
static_assert(sizeof(FakeScene::tableId) == 8 && sizeof(Handle) == 16);

} // namespace fake

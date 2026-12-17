#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace cc::render::baseline {

// The current JS update starts after the previous endFrame. beginFrame assigns its
// frame number without clearing the events already received from that update.
class MembershipWindow {
public:
    struct Event {
        std::string id;
        bool added;
        bool logical;
        bool beforeBegin;
    };
    struct Sample {
        uint32_t frame{0};
        uint32_t registrations{0};
        uint32_t removalHooks{0};
        uint32_t additions{0};
        uint32_t removals{0};
        bool valid{true};
        std::vector<Event> events;
    };
    // A bounded synchronous witness, never a persistent model identity.
    struct Key {
        const void *model;
        const void *scene;
        uint64_t nodeToken;
    };

    void reset(bool enabled, bool trace) {
        _enabled = enabled;
        _trace = enabled && trace;
        clear();
    }

    void beginFrame(uint32_t frame) {
        if (!_enabled) return;
        if (_open) clear(); // an interrupted frame must never be replayed
        finishRefresh();
        _sample.frame = frame;
        _open = true;
    }

    Sample endFrame() {
        if (!_open) return {};
        finishRefresh();
        Sample result = std::move(_sample);
        clear();
        return result;
    }

    // JS MeshRenderer rebuilds the still-attached model before rebinding it.
    // Only a confirmed destroy -> initialize -> detach -> attach is a refresh.
    void destroying(Key key) {
        if (!_enabled) return;
        finishRefresh();
        if (key.scene && key.nodeToken) {
            _key = key;
            _phase = Phase::DESTROYED;
        }
    }

    void initializing(const void *model, const void *scene) {
        if (!_enabled) return;
        if (_phase == Phase::DESTROYED && _key.model == model && _key.scene == scene) {
            _phase = Phase::REINITIALIZED;
        } else {
            finishRefresh();
        }
    }

    void record(Key key, bool added, bool changed, const char *id) {
        if (!_enabled) return;
        if (added) ++_sample.registrations;
        else ++_sample.removalHooks;

        const bool same = changed && _key.model == key.model && _key.scene == key.scene
                       && _key.nodeToken == key.nodeToken;
        const bool pending = same && !added && _phase == Phase::REINITIALIZED;
        const bool rebound = same && added && _phase == Phase::DETACHED;
        if (pending) {
            _phase = Phase::DETACHED;
        } else if (rebound) {
            _phase = Phase::NONE;
            _key = {};
        } else {
            finishRefresh();
        }
        const bool logical = changed && !pending && !rebound;
        if (logical) {
            if (added) ++_sample.additions;
            else ++_sample.removals;
        }
        if (_trace) _sample.events.push_back({id, added, logical, !_open});
    }

private:
    enum class Phase { NONE, DESTROYED, REINITIALIZED, DETACHED };

    void finishRefresh() {
        if (_phase == Phase::DETACHED) {
            // No matching return. Preserve the actual exit and flag the interrupted sample.
            ++_sample.removals;
            if (_trace) _sample.events.back().logical = true;
            _sample.valid = false;
        }
        _phase = Phase::NONE;
        _key = {};
    }

    void clear() {
        _open = false;
        _phase = Phase::NONE;
        _key = {};
        _sample = {};
    }

    bool _enabled{false};
    bool _trace{false};
    bool _open{false};
    Phase _phase{Phase::NONE};
    Key _key{};
    Sample _sample;
};

} // namespace cc::render::baseline

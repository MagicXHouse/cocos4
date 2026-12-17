#include "render-baseline/MembershipWindow.h"

#include <cstdlib>
#include <iostream>
#include <sstream>
#include <string>

using Window = cc::render::baseline::MembershipWindow;

// Ordered event notation: b = before beginFrame, f = in frame,
// +/- = logical entry/exit, >/< = hook only.
static void check(const char *name, const Window::Sample &s, const std::string &expected) {
    std::ostringstream os;
    os << s.frame << ' ' << s.registrations << '/' << s.removalHooks << ' '
       << s.additions << '/' << s.removals << ' ' << (s.valid ? "valid" : "invalid");
    for (const auto &e : s.events) {
        os << ' ' << (e.beforeBegin ? 'b' : 'f')
           << (e.logical ? (e.added ? '+' : '-') : (e.added ? '>' : '<')) << e.id;
    }
    std::cout << name << " expected=[" << expected << "] actual=[" << os.str() << "]\n";
    if (os.str() != expected) std::exit(1);
}

int main() {
    Window w;
    int a{}, b{}, scene{};
    const Window::Key A{&a, &scene, 1}, B{&b, &scene, 2};
    auto add = [&]() { w.record(A, true, true, "A"); };
    auto remove = [&]() { w.record(A, false, true, "A"); };
    auto rebuild = [&]() {
        w.destroying(A);
        w.initializing(A.model, A.scene);
        remove();
    };

    add();
    w.beginFrame(9);
    remove();
    check("default-off", w.endFrame(), "0 0/0 0/0 valid");
    w.reset(true, true);
    add();
    remove();
    w.beginFrame(10);
    check("before", w.endFrame(), "10 1/1 1/1 valid b+A b-A");
    w.beginFrame(11);
    add();
    remove();
    check("after", w.endFrame(), "11 1/1 1/1 valid f+A f-A");
    add();
    w.beginFrame(12);
    remove();
    w.record(B, true, true, "B");
    check("mixed", w.endFrame(), "12 2/1 2/1 valid b+A f-A f+B");
    w.record(B, false, true, "B");
    w.beginFrame(13);
    check("remove-only", w.endFrame(), "13 0/1 0/1 valid b-B");
    w.beginFrame(14);
    check("idle", w.endFrame(), "14 0/0 0/0 valid");
    w.beginFrame(15);
    add();
    check("add-only", w.endFrame(), "15 1/0 1/0 valid f+A");
    rebuild();
    add();
    w.beginFrame(16);
    remove();
    add();
    remove();
    add();
    check("refresh-then-reenable", w.endFrame(), "16 3/3 2/2 valid b<A b>A f-A f+A f-A f+A");
    w.beginFrame(17);
    w.record(A, true, false, "A");
    remove();
    w.record(B, true, true, "A");
    check("duplicate-then-replace", w.endFrame(), "17 2/1 1/1 valid f>A f-A f+A");
    w.record(B, false, true, "A");
    w.reset(false, false); // test-only state reset, no process environment change
    add();
    w.reset(true, true);
    w.beginFrame(18);
    check("reopen-pending", w.endFrame(), "18 0/0 0/0 valid");
    w.beginFrame(19);
    add();
    w.reset(false, false);
    w.reset(true, true);
    w.beginFrame(20);
    check("reopen-active", w.endFrame(), "20 0/0 0/0 valid");
    add();
    w.beginFrame(21);
    rebuild();
    check("interrupted-rebind", w.endFrame(), "21 1/1 1/1 invalid b+A f-A");
    w.beginFrame(22);
    add();
    check("recovered", w.endFrame(), "22 1/0 1/0 valid f+A");
    w.beginFrame(23);
    rebuild();
    w.record({&a, &scene, 3}, true, true, "C");
    check("reused-address-new-node", w.endFrame(), "23 1/1 1/1 invalid f-A f+C");
    w.beginFrame(24);
    add();
    w.beginFrame(25);
    check("abandoned-frame", w.endFrame(), "25 0/0 0/0 valid");
    w.reset(true, false);
    w.record(A, true, true, nullptr);
    w.beginFrame(26);
    rebuild();
    add();
    const auto perf = w.endFrame();
    check("performance", perf, "26 2/1 1/0 valid");
    if (perf.events.capacity() != 0) return 2;
    return 0;
}

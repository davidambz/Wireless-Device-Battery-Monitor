#include "../src/drivers/gmk67_estimate.h"
#include <cassert>
#include <cstdio>
using namespace gmk67;

int main() {
    constexpr std::uint64_t t0 = 1795000000;
    // unknown until the cable is seen, and typing does not change that
    {
        State st;
        Tick(st, t0, false, true);
        assert(Percent(st) == -1);
        Tick(st, t0 + 60, true, false);
        assert(Percent(st) == 0);
    }
    // 0 -> 100% on the cable in 8.5 h of one-minute samples, never above 100
    {
        State st;
        st.milli = 0;
        st.lastTick = t0;
        std::uint64_t t = t0;
        for (int i = 0; i < 505; ++i) Tick(st, t += 60, true, false);
        assert(Percent(st) < 100);
        for (int i = 0; i < 20; ++i) Tick(st, t += 60, true, false);
        assert(Percent(st) == 100);
    }
    // a long gap (PC asleep) only counts kMaxStepSec of charging
    {
        State st;
        st.milli = 0;
        st.lastTick = t0;
        Tick(st, t0 + 8 * 3600, true, false);
        assert(st.milli == (int)(kMaxStepSec * kFull / kChargeSec));
    }
    // typing: one step per active minute, at most once per minute; idle minutes are free
    {
        State st;
        st.milli = kFull;
        st.lastTick = t0;
        Tick(st, t0 + 60, false, true);
        Tick(st, t0 + 61, false, true);   // same minute
        Tick(st, t0 + 120, false, false); // idle
        assert(st.milli == kFull - kDrainPerMinute);
    }
    // a full charge lasts kActiveMinutes of typing, then stays at 0
    {
        State st;
        st.milli = kFull;
        std::uint64_t t = t0;
        for (int i = 0; i < kActiveMinutes - 100; ++i) Tick(st, t += 60, false, true);
        assert(Percent(st) > 0);
        for (int i = 0; i < 200; ++i) Tick(st, t += 60, false, true);
        assert(Percent(st) == 0);
    }
    std::puts("gmk67_estimate_test: ok");
}

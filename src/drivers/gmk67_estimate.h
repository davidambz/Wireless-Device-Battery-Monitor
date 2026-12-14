#pragma once
// Battery estimate for the Zuoya GMK67 on its 2.4 GHz dongle (05AC:024F "USB Dongle"), which has no
// readable battery level (the dongle answers every query itself; nothing in its config or RAM tracks the
// keyboard's battery). The level shown is a deliberately pessimistic estimate:
//  * Cable plugged in (the keyboard enumerates as a second 05AC:024F device, "USB DEVICE"): charging,
//    0 -> 100% in kChargeSec, measured 2026-12-03 from empty to the green LED (~8.5 h, no slack).
//  * On battery: every minute with keyboard traffic through the dongle costs 100% / kActiveMinutes.
//    Charges lasted 5120 active minutes (2026-11-17 .. 12-03, charge level at start unknown) and 3085
//    (from the green LED 2026-12-04 00:40 to death 2026-12-13 21:55, counted by this driver). The
//    shorter one is used, at 85%, so 0% is shown with roughly 15% still left.
// Time the app is not running (PC off or asleep) is not counted either way. Plain C++ so it can be
// tested without Windows.
#include <algorithm>
#include <cstdint>

namespace gmk67 {

constexpr int kFull = 100000;                     // level in thousandths of a percent
constexpr std::uint64_t kChargeSec = 8 * 3600 + 1800;
constexpr int kActiveMinutes = 3085 * 85 / 100;   // 2622
constexpr std::uint64_t kMaxStepSec = 180;        // a longer gap between ticks is not counted as charging
constexpr int kDrainPerMinute = (kFull + kActiveMinutes - 1) / kActiveMinutes;  // rounded up: never slower

struct State {
    int milli = -1;                     // 0..kFull, -1 while unknown (never seen on the cable)
    std::uint64_t lastTick = 0;         // seconds
    std::uint64_t lastActiveMinute = 0; // minute (seconds / 60) that was last charged for typing
};

// One sample: `cable` = keyboard on USB power, `typed` = keyboard traffic since the previous sample.
// Returns true when the state changed.
inline bool Tick(State& st, std::uint64_t now, bool cable, bool typed) {
    State before = st;
    std::uint64_t step = st.lastTick && now > st.lastTick ? std::min(now - st.lastTick, kMaxStepSec) : 0;
    if (cable) {
        if (st.milli < 0) st.milli = 0;  // first sighting: assume empty, the safe side
        st.milli = (int)std::min<std::uint64_t>(kFull, st.milli + step * kFull / kChargeSec);
    } else if (typed && st.milli >= 0 && now / 60 != st.lastActiveMinute) {
        st.milli = std::max(0, st.milli - kDrainPerMinute);
        st.lastActiveMinute = now / 60;
    }
    st.lastTick = now;
    return st.milli != before.milli || st.lastActiveMinute != before.lastActiveMinute || st.lastTick != before.lastTick;
}

// Percent to show (0..100), or -1 while unknown.
inline int Percent(const State& st) { return st.milli < 0 ? -1 : st.milli / 1000; }

}  // namespace gmk67

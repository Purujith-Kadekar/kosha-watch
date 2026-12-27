#include "os/os_power.h"
#include <atomic>
#include "os/os_events.h"   // Agent 1 adds OS_EV_POWER_STATE and defines OS_HAVE_EV_POWER_STATE there

namespace {
constexpr uint32_t TIMEOUT_MIN_MS = 5000, TIMEOUT_MAX_MS = 300000;
constexpr uint32_t BTN_WAKE_GUARD_MS = 900;   // a "short press" is < 800 ms

std::atomic<uint8_t> s_state{(uint8_t)OsPowerState::Active};
std::atomic<uint8_t> s_wakeBits{0};           // bit n = reason n pending
uint32_t s_timeout = 15000, s_lastActivity = 0, s_btnWakeMs = 0;
bool s_btnGuard = false, s_aodEnabled = true, s_hold = false, s_glance = false;
const uint32_t GLANCE_MS = 6000;              // lit time after a wrist raise that nobody touched: saves battery
OsPowerChangeFn s_fn = nullptr;
void* s_ctx = nullptr;

void go(OsPowerState to) {
    OsPowerState from = os_power_state();
    if (from == to) return;
    s_state.store((uint8_t)to);
    if (s_fn) s_fn(from, to, s_ctx);
#if defined(OS_HAVE_EV_POWER_STATE)
    os_events_post(OS_EV_POWER_STATE, (int32_t)to);
#endif
}
}  // namespace

OsPowerState os_power_state() { return (OsPowerState)s_state.load(); }
bool os_power_dark() { auto s = os_power_state(); return s == OsPowerState::Aod || s == OsPowerState::Off; }
bool os_power_aod_enabled() { return s_aodEnabled; }
uint32_t os_power_timeout_ms() { return s_timeout; }
uint32_t os_power_dim_after_ms() {
    uint32_t window = s_timeout / 3 < 5000 ? s_timeout / 3 : 5000;
    return s_timeout - window;
}

void os_power_wake(uint8_t reason) { s_wakeBits.fetch_or((uint8_t)(1u << (reason & 3))); }

void os_power_set_timeout_ms(uint32_t ms) {
    s_timeout = ms < TIMEOUT_MIN_MS ? TIMEOUT_MIN_MS : ms > TIMEOUT_MAX_MS ? TIMEOUT_MAX_MS : ms;
}

void os_power_set_aod_enabled(bool on) {
    s_aodEnabled = on;
    if (!on && os_power_state() == OsPowerState::Aod) go(OsPowerState::Off);
    else if (on && os_power_state() == OsPowerState::Off) go(OsPowerState::Aod);
}

void os_power_init(uint32_t nowMs, OsPowerChangeFn fn, void* ctx) {
    s_fn = fn; s_ctx = ctx;
    s_state.store((uint8_t)OsPowerState::Active);
    s_wakeBits.store(0);
    s_lastActivity = nowMs;
    s_btnGuard = false;
    s_hold = false;
    s_glance = false;
}

void os_power_set_hold(bool on, uint32_t nowMs) {
    if (on == s_hold) return;
    s_hold = on;
    if (!on) s_lastActivity = nowMs;          // or unplugging after an hour would blank the screen at once
}
bool os_power_held() { return s_hold; }

void os_power_update(uint32_t nowMs) {
    uint8_t wake = s_wakeBits.exchange(0);
    if (wake) {
        s_lastActivity = nowMs;
        const uint8_t motion = 1u << 2;
        if (wake != motion) s_glance = false;                 // touch, button or an alert: the normal timeout
        else if (os_power_dark()) s_glance = true;
        if (os_power_dark() && (wake & (1u << 1))) { s_btnGuard = true; s_btnWakeMs = nowMs; }
        go(OsPowerState::Active);
        return;
    }
    OsPowerState s = os_power_state();
    if (s == OsPowerState::Aod || s == OsPowerState::Off) return;
    uint32_t idle = nowMs - s_lastActivity;
    const uint32_t limit = s_glance && s_timeout > GLANCE_MS ? GLANCE_MS : s_timeout;
    if (idle >= limit && !s_hold) go(s_aodEnabled ? OsPowerState::Aod : OsPowerState::Off);
    else if (s == OsPowerState::Active && idle >= os_power_dim_after_ms()) go(OsPowerState::Dim);
}

bool os_power_wake_press_pending(uint32_t nowMs) {
    return s_btnGuard && nowMs - s_btnWakeMs < BTN_WAKE_GUARD_MS;
}

void os_power_force_off() {
    s_wakeBits.store(0);
    s_btnGuard = false;
    go(OsPowerState::Off);
}

bool os_power_sleep_now(uint32_t nowMs) {
    if (s_btnGuard) {
        s_btnGuard = false;
        if (nowMs - s_btnWakeMs < BTN_WAKE_GUARD_MS) return false;
    }
    s_wakeBits.store(0);
    go(s_aodEnabled ? OsPowerState::Aod : OsPowerState::Off);
    return true;
}

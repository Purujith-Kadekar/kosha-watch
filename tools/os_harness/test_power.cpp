// Host tests for Agent 2: os_power state machine and the AXP2101 charge-done / rail handling.
#include <stdio.h>
#include <string.h>
#include "os/os_power.h"
#include "pmu_manager.h"
#include "board_i2c.h"
#include "os/os_events.h"

[[maybe_unused]] static int posted = -1;                 // last OS_EV_POWER_STATE payload
#if defined(OS_HAVE_EV_POWER_STATE)
bool os_events_post(OsEventId id, int32_t a, int32_t) { if (id == OS_EV_POWER_STATE) posted = a; return true; }
#endif

uint32_t g_ms = 1000;
static uint8_t g_reg[256];
bool boardI2cBegin() { return true; }
bool i2cProbe(uint8_t) { return true; }
bool i2cReadReg(uint8_t, uint8_t r, uint8_t& v) { v = g_reg[r]; return true; }
bool i2cReadRegs(uint8_t, uint8_t r, uint8_t* b, size_t n) { memcpy(b, g_reg + r, n); return true; }
bool i2cWriteReg(uint8_t, uint8_t r, uint8_t v) { g_reg[r] = v; return true; }

static int pass = 0, fail = 0;
#define CHECK(x) do { if (x) pass++; else { fail++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)

static int changes = 0;
static void onChange(OsPowerState, OsPowerState, void*) { changes++; }
static OsPowerState at(uint32_t t) { os_power_update(t); return os_power_state(); }
typedef OsPowerState S;

static void power() {
    os_power_init(0, onChange, nullptr);
    os_power_set_aod_enabled(false);
    os_power_set_timeout_ms(15000);
    CHECK(os_power_dim_after_ms() == 10000);
    CHECK(at(9999) == S::Active);
    CHECK(at(10000) == S::Dim);
    CHECK(at(14999) == S::Dim);
    CHECK(at(15000) == S::Off);
#if defined(OS_HAVE_EV_POWER_STATE)
    CHECK(posted == (int)S::Off);
#endif
    CHECK(at(999999) == S::Off);

    os_power_wake(0);
    CHECK(os_power_state() == S::Off);                // applied on the loop task only
    CHECK(at(1000000) == S::Active);

    os_power_set_timeout_ms(5000);                    // contract choices 5/10/30 s
    CHECK(at(1003000) == S::Active);
    CHECK(at(1003400) == S::Dim);
    CHECK(at(1005000) == S::Off);
    os_power_set_timeout_ms(1);       CHECK(os_power_timeout_ms() == 5000);
    os_power_set_timeout_ms(9000000); CHECK(os_power_timeout_ms() == 300000);
    os_power_set_timeout_ms(30000);   CHECK(os_power_dim_after_ms() == 25000);

    os_power_set_aod_enabled(true);                   // while dark: Off -> Aod
    CHECK(os_power_state() == S::Aod);
    CHECK(os_power_dark());
    os_power_set_aod_enabled(false); CHECK(os_power_state() == S::Off);

    // PWR press wakes; the release of that same press must not sleep it again.
    os_power_wake(1); CHECK(at(2000000) == S::Active);
    CHECK(os_power_wake_press_pending(2000100));
    CHECK(os_power_sleep_now(2000200) == false);
    CHECK(!os_power_wake_press_pending(2000201));      // consumed
    CHECK(os_power_state() == S::Active);
    CHECK(os_power_sleep_now(2000400) == true);       // the next press does
    CHECK(os_power_state() == S::Off);
    os_power_wake(1); at(3000000);
    CHECK(os_power_sleep_now(3001000) == true);       // much later: a real press
    os_power_wake(0); at(4000000);
    CHECK(os_power_sleep_now(4000100) == true);       // touch wake has no guard

    os_power_init(0xFFFFFF00u, onChange, nullptr);    // millis() wrap
    os_power_set_timeout_ms(10000);
    CHECK(at(0x00000100u) == S::Active);
    CHECK(at(0xFFFFFF00u + 10000u) == S::Off);
}

static void hold() {
    os_power_init(0, onChange, nullptr);
    os_power_set_aod_enabled(true);
    os_power_set_timeout_ms(15000);
    os_power_set_hold(true, 0);
    CHECK(os_power_held());
    CHECK(at(10000) == S::Dim);
    CHECK(at(15000) == S::Dim);                        // never AOD / off by itself
    CHECK(at(3600000) == S::Dim);
    os_power_wake(0); CHECK(at(3600100) == S::Active); // touch un-dims
    CHECK(at(3610100) == S::Dim);
    CHECK(os_power_sleep_now(3620000) && os_power_state() == S::Aod);   // PWR still works
    os_power_set_hold(true, 3620001);
    CHECK(at(3700000) == S::Aod);                      // and the hold does not undo it
    os_power_wake(1); CHECK(at(4000000) == S::Active);
    CHECK(at(9000000) == S::Dim);
    os_power_set_hold(false, 9000000);                 // unplugged: a full timeout from now, not at once
    CHECK(at(9000100) == S::Dim);
    CHECK(at(9014999) == S::Dim);
    CHECK(at(9015000) == S::Aod);
    os_power_set_hold(true, 9016000);
    CHECK(at(9016100) == S::Aod);                      // a hold alone does not wake
    os_power_init(0, onChange, nullptr);
    CHECK(!os_power_held());
}

static void glance() {
    os_power_init(0, onChange, nullptr);
    os_power_set_aod_enabled(true);
    os_power_set_timeout_ms(30000);
    CHECK(at(30000) == S::Aod);
    os_power_wake(2); CHECK(at(40000) == S::Active);
    CHECK(at(45999) != S::Aod);
    CHECK(at(46000) == S::Aod);                        // a raise alone: 6 s
    os_power_wake(2); CHECK(at(50000) == S::Active);
    os_power_wake(3); CHECK(at(51000) == S::Active);   // then touched: the full timeout again
    CHECK(at(60000) != S::Aod);
    CHECK(at(81000) == S::Aod);
}

static void inputLimit() {
    const uint8_t cases[][2] = {{0x00, 0x01}, {0x01, 0x01}, {0x04, 0x04}, {0x05, 0x05}};   // only 100 mA is raised
    for (auto& c : cases) {
        memset(g_reg, 0, sizeof g_reg);
        g_reg[0x16] = c[0];
        PmuManager p;
        CHECK(p.begin());
        CHECK(g_reg[0x16] == c[1]);
        CHECK((g_reg[0x62] & 0x1F) == 9);              // charge current unchanged: 300 mA
    }
}

static void setMv(uint16_t mv) { g_reg[0x34] = mv >> 8; g_reg[0x35] = mv & 0xFF; }

static void pmu() {
    memset(g_reg, 0, sizeof g_reg);
    g_reg[0x80] = 0x1F; g_reg[0x90] = 0xFF; g_reg[0x91] = 0x01;
    g_reg[0x00] = (1 << 3) | (1 << 5);                // battery present, USB
    g_reg[0x01] = 0x20 | 2;                           // charging, constant current
    setMv(4150);
    PmuManager p;
    CHECK(p.begin());
    CHECK(g_reg[0x80] == 0x11);                       // DCDC1 and DCDC5 untouched
    CHECK(g_reg[0x90] == 0x0F);                       // ALDO1..4 stay on
    CHECK(g_reg[0x91] == 0x00);
    g_ms += 5000;
    uint8_t before = p.getBatteryPercent();
    CHECK(before < 100);
    g_reg[0x01] = 4;                                  // standby, charge done
    setMv(4140);                                      // below the old 4150 mV heuristic
    g_ms += 5000;
    CHECK(p.getBatteryPercent() == 100);
    g_reg[0x00] = 1 << 3;                             // unplugged
    g_reg[0x01] = 0x40;
    g_ms += 5000;
    CHECK(p.getBatteryPercent() >= 99);               // no sudden drop
}

int main() {
    power(); hold(); glance(); pmu(); inputLimit();
    printf("power tests: %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}

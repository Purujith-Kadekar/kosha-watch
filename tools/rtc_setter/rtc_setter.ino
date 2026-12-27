/*
 * rtc_setter.ino — set and verify the PCF85063 RTC on the Waveshare ESP32-S3-Touch-AMOLED-2.06
 *
 * Standalone sketch (Arduino IDE). It does not touch the vault firmware.
 *
 *   Board:            ESP32S3 Dev Module
 *   USB CDC On Boot:  Enabled        (so Serial works over the USB-C port)
 *   Serial Monitor:   115200 baud, line ending "Newline"
 *
 * IMPORTANT — the RTC must hold UTC.
 *   The vault's 2FA (TOTP) codes are calculated from the RTC and only come out right when the
 *   RTC is UTC. The firmware shows local time (IST = UTC+5:30) by adding the offset. So this sketch
 *   lets you type IST (what your phone shows) and stores UTC.
 *
 * Commands (type in the Serial Monitor and press Enter):
 *   set 2026-11-27 09:41:00       local time (IST by default)  -> stored as UTC
 *   setutc 2026-11-27 04:11:00    time given directly in UTC
 *   epoch 1796098260              Unix time (UTC)
 *   build                         set from this sketch's compile time (treated as IST; approximate)
 *   show                          print the time now
 *   help
 * The time is also printed once a second. "OSC STOPPED" means the chip lost power at some point and
 * the time was not valid; setting the time clears that flag.
 *
 * For a to-the-second result run:   python set_rtc_from_pc.py COM5      (sends your PC's exact time)
 */
#include <Wire.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

// ---- hardware (Waveshare ESP32-S3-Touch-AMOLED-2.06) ----
static const int  SDA_PIN  = 15;
static const int  SCL_PIN  = 14;
static const uint8_t RTC_ADDR = 0x51;          // PCF85063ATL

// ---- local time zone: minutes ahead of UTC (India = 330) ----
static const int TZ_OFFSET_MIN = 330;

// PCF85063 registers
static const uint8_t REG_CTRL1 = 0x00;         // bit5 STOP, bit1 12/24h
static const uint8_t REG_SEC   = 0x04;         // bit7 = OS (oscillator stopped)

struct DT { int y, mo, d, h, mi, s, wd; };

// ---------- I2C helpers ----------
static bool rdRegs(uint8_t reg, uint8_t* buf, size_t n) {
  Wire.beginTransmission(RTC_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) {            // repeated start
    Wire.beginTransmission(RTC_ADDR); Wire.write(reg);
    if (Wire.endTransmission() != 0) return false;   // fall back to stop + start
  }
  if (Wire.requestFrom((int)RTC_ADDR, (int)n) != (int)n) return false;
  for (size_t i = 0; i < n; i++) buf[i] = Wire.read();
  return true;
}
static bool wrRegs(uint8_t reg, const uint8_t* buf, size_t n) {
  Wire.beginTransmission(RTC_ADDR);
  Wire.write(reg);
  for (size_t i = 0; i < n; i++) Wire.write(buf[i]);
  return Wire.endTransmission() == 0;
}
static uint8_t toBcd(int v)   { return (uint8_t)(((v / 10) << 4) | (v % 10)); }
static int     fromBcd(uint8_t b) { return (b >> 4) * 10 + (b & 0x0F); }

// ---------- calendar maths (no libc time zone dependence) ----------
static int64_t daysFromCivil(int y, unsigned m, unsigned d) {
  y -= m <= 2;
  const int era = (y >= 0 ? y : y - 399) / 400;
  const unsigned yoe = (unsigned)(y - era * 400);
  const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return (int64_t)era * 146097 + (int64_t)doe - 719468;
}
static void civilFromDays(int64_t z, int& y, int& m, int& d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned doe = (unsigned)(z - era * 146097);
  const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = (int)yoe + (int)era * 400;
  const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const unsigned mp = (5 * doy + 2) / 153;
  d = (int)(doy - (153 * mp + 2) / 5 + 1);
  m = (int)(mp < 10 ? mp + 3 : mp - 9);
  y += (m <= 2);
}
static int64_t epochOf(const DT& t) {
  return daysFromCivil(t.y, (unsigned)t.mo, (unsigned)t.d) * 86400LL + t.h * 3600 + t.mi * 60 + t.s;
}
static DT dtOf(int64_t e) {
  DT t;
  int64_t days = e >= 0 ? e / 86400 : -((-e + 86399) / 86400);
  int64_t sod = e - days * 86400;
  civilFromDays(days, t.y, t.mo, t.d);
  t.h = (int)(sod / 3600); t.mi = (int)((sod % 3600) / 60); t.s = (int)(sod % 60);
  t.wd = (int)(((days % 7) + 11) % 7);               // 1970-01-01 was a Thursday; 0 = Sunday
  return t;
}
static bool validDT(const DT& t) {
  if (t.y < 2024 || t.y > 2099) return false;        // PCF85063 stores 2000-2099; firmware treats < 2024 as "unset"
  if (t.mo < 1 || t.mo > 12 || t.d < 1 || t.d > 31) return false;
  if (t.h < 0 || t.h > 23 || t.mi < 0 || t.mi > 59 || t.s < 0 || t.s > 59) return false;
  DT r = dtOf(epochOf(t));                           // rejects 31 Feb etc.
  return r.y == t.y && r.mo == t.mo && r.d == t.d;
}

// ---------- RTC access ----------
static bool rtcRead(DT& t, bool& osStopped) {
  uint8_t b[7];
  if (!rdRegs(REG_SEC, b, 7)) return false;
  osStopped = (b[0] & 0x80) != 0;
  t.s = fromBcd(b[0] & 0x7F); t.mi = fromBcd(b[1] & 0x7F); t.h = fromBcd(b[2] & 0x3F);
  t.d = fromBcd(b[3] & 0x3F); t.wd = b[4] & 0x07;       t.mo = fromBcd(b[5] & 0x1F);
  t.y = 2000 + fromBcd(b[6]);
  return true;
}
static bool rtcWriteUtc(const DT& in) {
  DT t = dtOf(epochOf(in));                              // normalise + weekday
  uint8_t c1;
  if (rdRegs(REG_CTRL1, &c1, 1)) {                       // 24-hour mode, clock running
    uint8_t want = c1 & ~((1 << 1) | (1 << 5));
    if (want != c1) wrRegs(REG_CTRL1, &want, 1);
  }
  uint8_t b[7] = { (uint8_t)(toBcd(t.s) & 0x7F),          // bit7 = 0 also clears the oscillator-stop flag
                   toBcd(t.mi), toBcd(t.h), toBcd(t.d), (uint8_t)t.wd, toBcd(t.mo), toBcd(t.y - 2000) };
  return wrRegs(REG_SEC, b, 7);
}

static const char* DOW[7] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
static void printDT(const char* tag, const DT& t) {
  Serial.printf("%s %04d-%02d-%02d %s %02d:%02d:%02d", tag, t.y, t.mo, t.d, DOW[t.wd % 7], t.h, t.mi, t.s);
}
static void printNow() {
  DT t; bool os;
  if (!rtcRead(t, os)) { Serial.println("RTC read FAILED (check I2C: SDA=15 SCL=14, address 0x51)"); return; }
  printDT("UTC", t);
  DT l = dtOf(epochOf(t) + (int64_t)TZ_OFFSET_MIN * 60);
  Serial.print("   |   ");
  printDT("LOCAL", l);
  Serial.printf("   |   epoch %lld%s\n", (long long)epochOf(t), os ? "   [OSC STOPPED - time not valid]" : "");
}

// set + read back + report
static void applyUtc(const DT& utc, const char* what) {
  if (!validDT(utc)) { Serial.println("ERROR: that is not a valid date/time (year must be 2024-2099)."); return; }
  if (!rtcWriteUtc(utc)) { Serial.println("ERROR: RTC write failed (I2C)."); return; }
  delay(1200);                                            // let the clock tick over, then verify
  DT r; bool os;
  if (!rtcRead(r, os)) { Serial.println("ERROR: could not read back."); return; }
  int64_t diff = epochOf(r) - epochOf(utc);
  Serial.printf("%s -> ", what); printNow();
  if (!os && diff >= 0 && diff <= 4) Serial.println("PASS: RTC set and running. You can now flash the watch firmware.");
  else Serial.printf("FAIL: read-back differs by %lld s (oscillator-stopped flag: %s)\n", (long long)diff, os ? "yes" : "no");
}

// ---------- command parsing ----------
static bool parseDT(const char* s, DT& t) {
  int y, mo, d, h, mi, sec = 0;
  int n = sscanf(s, "%d-%d-%d %d:%d:%d", &y, &mo, &d, &h, &mi, &sec);
  if (n < 5) return false;
  t.y = y; t.mo = mo; t.d = d; t.h = h; t.mi = mi; t.s = sec; t.wd = 0;
  return true;
}
static void help() {
  Serial.println("Commands:  set YYYY-MM-DD HH:MM:SS   (local/IST -> stored as UTC)");
  Serial.println("           setutc YYYY-MM-DD HH:MM:SS");
  Serial.println("           epoch <unix seconds UTC>");
  Serial.println("           build   |   show   |   help");
  Serial.println("           verify  (60 s drift check: RTC vs this PC, prints every 10 s)");
  Serial.println("           tz      (print the assumed timezone)");
}

// 60-second drift check: after `set`, confirms the crystal actually keeps time.
static void runVerify() {
  Serial.println("verify: watching the RTC for 60 s against millis() ...");
  DT a; bool os;
  if (!rtcRead(a, os)) { Serial.println("ERROR: could not read the RTC."); return; }
  int64_t e0 = epochOf(a);
  uint32_t t0 = millis();
  for (int step = 1; step <= 6; step++) {
    while (millis() - t0 < (uint32_t)step * 10000UL) delay(200);
    DT b; rtcRead(b, os);
    int64_t rtcAdv = epochOf(b) - e0;
    int64_t pcAdv  = (millis() - t0) / 1000;
    Serial.printf("  +%2ds : RTC %+lld s vs PC %+lld s   drift %+lld s%s\n",
                  step * 10, (long long)rtcAdv, (long long)pcAdv,
                  (long long)(rtcAdv - pcAdv), os ? "   [OSC STOPPED]" : "");
  }
  Serial.println("verify done. |drift| <= ~2 s/min is normal; more means the crystal or backup cell is bad.");
}
static int monthFromName(const char* m) {
  static const char* N[12] = {"Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"};
  for (int i = 0; i < 12; i++) if (!strncmp(m, N[i], 3)) return i + 1;
  return 1;
}
static void handleLine(char* line) {
  while (*line == ' ') line++;
  if (!*line) return;
  DT t;
  if (!strncmp(line, "setutc ", 7)) {
    if (parseDT(line + 7, t)) applyUtc(t, "setutc"); else Serial.println("Format: setutc 2026-11-27 04:11:00");
  } else if (!strncmp(line, "set ", 4)) {
    if (parseDT(line + 4, t)) applyUtc(dtOf(epochOf(t) - (int64_t)TZ_OFFSET_MIN * 60), "set");
    else Serial.println("Format: set 2026-11-27 09:41:00");
  } else if (!strncmp(line, "epoch ", 6)) {
    applyUtc(dtOf(atoll(line + 6)), "epoch");
  } else if (!strncmp(line, "build", 5)) {
    char mon[4]; int d, y, h, mi, s;
    sscanf(__DATE__, "%3s %d %d", mon, &d, &y); sscanf(__TIME__, "%d:%d:%d", &h, &mi, &s);
    DT b = { y, monthFromName(mon), d, h, mi, s, 0 };
    Serial.println("(build time is when the sketch was COMPILED; use 'set' for an exact value)");
    applyUtc(dtOf(epochOf(b) - (int64_t)TZ_OFFSET_MIN * 60), "build");
  } else if (!strncmp(line, "show", 4)) {
    printNow();
  } else if (!strncmp(line, "verify", 6)) {
    runVerify();
  } else if (!strncmp(line, "tz", 2)) {
    Serial.printf("TZ = UTC%+d min (IST). Edit TZ_OFFSET_MIN at the top of the sketch to change.\n", TZ_OFFSET_MIN);
  } else {
    help();
  }
}

void setup() {
  Serial.begin(115200);
  uint32_t t0 = millis();
  while (!Serial && millis() - t0 < 3000) delay(10);
  Wire.begin(SDA_PIN, SCL_PIN);
  Wire.setClock(400000);
  Serial.println();
  Serial.println("=== SecureVault watch - EXCLUSIVE RTC setter ===");
  Serial.println("Workflow: 1) `set` the time  2) `verify` (60 s)  3) re-flash the vault firmware.");
  Wire.beginTransmission(RTC_ADDR);
  if (Wire.endTransmission() != 0) Serial.println("RTC NOT FOUND at 0x51. Check the board / that the Arduino board is ESP32S3 Dev Module.");
  else Serial.println("RTC found at 0x51.");
  Serial.printf("Local time zone: UTC%+d min (edit TZ_OFFSET_MIN to change)\n", TZ_OFFSET_MIN);
  help();
  printNow();
}

void loop() {
  static char line[64]; static int n = 0; static uint32_t last = 0;
  while (Serial.available()) {
    int c = Serial.read();
    if (c == '\r') continue;
    if (c == '\n') { line[n] = 0; n = 0; handleLine(line); }
    else if (n < (int)sizeof(line) - 1) line[n++] = (char)c;
  }
  if (millis() - last >= 1000) {
    last = millis();
    DT t; bool os;
    if (rtcRead(t, os))
      Serial.printf("tick %04d-%02d-%02d %02d:%02d:%02d UTC%s\n", t.y, t.mo, t.d, t.h, t.mi, t.s, os ? "  [OSC STOPPED]" : "");
  }
}

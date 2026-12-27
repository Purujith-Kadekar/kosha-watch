#include "rtc_manager.h"
#include "board_config.h"
#include "board_i2c.h"

static byte bcd2d(byte b) { return (b >> 4) * 10 + (b & 0x0F); }
static const uint8_t REG_CTRL1 = 0x00;   // bit5 STOP, bit1 12_24h
static const uint8_t REG_SEC   = 0x04;   // bit7 = OS (oscillator stopped -> time not trustworthy)
static byte d2bcd(byte v) { return ((v / 10) << 4) | (v % 10); }

// Howard Hinnant's days_from_civil / civil_from_days
static int32_t daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  int32_t era = (y >= 0 ? y : y - 399) / 400;
  unsigned yoe = (unsigned)(y - era * 400);
  unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + (int32_t)doe - 719468;
}

static void civilFromDays(int32_t z, int& y, unsigned& m, unsigned& d) {
  z += 719468;
  int32_t era = (z >= 0 ? z : z - 146096) / 146097;
  unsigned doe = (unsigned)(z - era * 146097);
  unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  y = (int)yoe + era * 400;
  unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  unsigned mp = (5 * doy + 2) / 153;
  d = doy - (153 * mp + 2) / 5 + 1;
  m = mp + (mp < 10 ? 3 : -9);
  y += (m <= 2);
}

bool RtcManager::begin() {
  boardI2cBegin();
  bool ping = i2cProbe(PCF85063_I2C_ADDR);

  // Force 24-hour mode and make sure the clock isn't halted (CTRL1: bit1 = 12/24h, bit5 = STOP).
  uint8_t c1 = 0;
  if (ping && i2cReadReg(PCF85063_I2C_ADDR, REG_CTRL1, c1)) {
    uint8_t want = c1 & ~((1 << 1) | (1 << 5));
    if (want != c1) i2cWriteReg(PCF85063_I2C_ADDR, REG_CTRL1, want);
  }

  // A bare address ping isn't proof the clock is readable; do one real read so
  // isOK() — and the "RTC: OK" boot line — means "I can read the time".
  byte h, m, s, dow, day, mon; int year;
  readFull(h, m, s, dow, day, mon, year);

  _ok = ping && (h != 255);
  return _ok;
}

void RtcManager::readFull(byte& h, byte& m, byte& s, byte& dow, byte& day, byte& mon, int& year) {
  h = m = s = 255; dow = day = mon = 0; year = 0;
  uint8_t b[7];
  if (!i2cReadRegs(PCF85063_I2C_ADDR, REG_SEC, b, sizeof(b))) return;
  s    = bcd2d(b[0] & 0x7F);
  m    = bcd2d(b[1] & 0x7F);
  h    = bcd2d(b[2] & 0x3F);
  day  = bcd2d(b[3] & 0x3F);
  dow  = b[4] & 0x07;
  mon  = bcd2d(b[5] & 0x1F);
  year = 2000 + bcd2d(b[6]);
}

uint32_t RtcManager::unixEpoch() {
  byte h, m, s, dow, day, mon; int year;
  readFull(h, m, s, dow, day, mon, year);
  if (h == 255) return 0;
  int32_t days = daysFromCivil(year, mon, day);
  return (uint32_t)days * 86400UL + (uint32_t)h * 3600UL + (uint32_t)m * 60UL + s;
}

bool RtcManager::readOSF() {
  // PCF85063 SECONDS register bit 7 (OS): set by the chip itself when its
  // oscillator has stopped (VDD and backup supply both lost), i.e. the time
  // cannot be trusted regardless of how plausible the date registers look.
  // It stays set until the firmware writes the seconds register with bit 7 = 0.
  uint8_t sec = 0;
  if (!i2cReadReg(PCF85063_I2C_ADDR, REG_SEC, sec)) return false;   // can't tell
  return (sec & 0x80) != 0;
}

void RtcManager::clearOSF() {
  uint8_t sec = 0;
  if (!i2cReadReg(PCF85063_I2C_ADDR, REG_SEC, sec)) return;
  if (sec & 0x80) i2cWriteReg(PCF85063_I2C_ADDR, REG_SEC, sec & 0x7F);
}

void RtcManager::debugPrint(Stream& out) {
  byte h, m, s, dow, day, mon; int year;
  readFull(h, m, s, dow, day, mon, year);
  uint32_t epoch = unixEpoch();
  bool osf = readOSF();
  out.printf("[RTC] raw read: %04d-%02d-%02d %02d:%02d:%02d  epoch=%lu  sane=%s\n",
             year, mon, day, h, m, s,
             (unsigned long)epoch,
             (epoch >= SANE_EPOCH) ? "yes" : "NO -- this is why the device boots to SET TIME");
  if (osf) {
    out.println("[RTC] OS (oscillator-stop) flag is SET -- the PCF85063 reports that its clock "
                "stopped (no main/backup power at some point). The time must be set again; "
                "setting it clears the flag. If it keeps coming back, check that the battery "
                "is connected (the RTC is backed up through the AXP2101).");
  } else if (h == 255) {
    out.println("[RTC] OS flag read as clear, but the 7-byte time read failed -- this points "
                "to an I2C comms problem rather than a lost-time problem. Run the I2C scan "
                "in diagnostics mode and confirm 0x51 shows up.");
  }
}

void RtcManager::writeFromEpoch(uint32_t epoch) {
  int32_t days = epoch / 86400UL;
  uint32_t secOfDay = epoch % 86400UL;
  byte h = secOfDay / 3600;
  byte m = (secOfDay % 3600) / 60;
  byte s = secOfDay % 60;
  int year; unsigned mon, day;
  civilFromDays(days, year, mon, day);
  byte dow = (byte)(((days % 7) + 7 + 4) % 7);      // 0 = Sunday (1970-01-01 was a Thursday)

  uint8_t buf[7] = {
    (uint8_t)(d2bcd(s) & 0x7F),       // bit7 = 0 -> also clears the OS flag
    d2bcd(m),
    d2bcd(h),
    d2bcd((byte)day),
    dow,
    d2bcd((byte)mon),
    d2bcd((byte)(year - 2000))
  };
  i2cWriteRegs(PCF85063_I2C_ADDR, REG_SEC, buf, sizeof(buf));
}

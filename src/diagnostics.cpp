#include "diagnostics.h"
#include "board_config.h"
#include "board_i2c.h"
#include "audio_manager.h"
#include <Wire.h>
#include <SPI.h>
#include <SD.h>
#include <math.h>

// Pin numbers come from board_config.h (Waveshare ESP32-S3-Touch-AMOLED-2.06).
namespace {
constexpr int PIN_SD_CS   = SD_CS;
constexpr int PIN_SD_MOSI = SD_MOSI;
constexpr int PIN_SD_SCK  = SD_SCK;
constexpr int PIN_SD_MISO = SD_MISO;
} // namespace

namespace Diagnostics {

// =========================================================================
// I2C Bus Scanner
// =========================================================================
void runI2CScan() {
    Serial.println("\n===== I2C BUS SCAN =====");
    boardI2cBegin();
    delay(50);

    struct Known { uint8_t addr; const char* name; };
    static const Known known[] = {
        { ES8311_I2C_ADDR,   "ES8311 audio codec" },
        { ES7210_I2C_ADDR,   "ES7210 mic ADC" },
        { AXP2101_I2C_ADDR,  "AXP2101 PMU" },
        { FT3168_I2C_ADDR,   "FT3168 touch" },
        { PCF85063_I2C_ADDR, "PCF85063 RTC" },
        { QMI8658_I2C_ADDR,  "QMI8658 IMU" },
    };

    int found = 0;
    bool seen[sizeof(known) / sizeof(known[0])] = {false};
    for (uint8_t addr = 1; addr < 127; addr++) {
        Wire.beginTransmission(addr);
        uint8_t err = Wire.endTransmission();
        if (err == 0) {
            found++;
            Serial.printf("  Found device at 0x%02X", addr);
            for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
                if (known[i].addr == addr) { Serial.printf("  <-- expected %s", known[i].name); seen[i] = true; }
            }
            Serial.println();
        }
    }

    if (found == 0) {
        Serial.printf("  [FAIL] No I2C devices found. SDA=GPIO%d SCL=GPIO%d.\n", I2C_SDA, I2C_SCL);
    } else {
        Serial.printf("  Scan complete: %d device(s) found.\n", found);
        for (size_t i = 0; i < sizeof(known) / sizeof(known[0]); i++) {
            if (!seen[i]) Serial.printf("  [WARN] expected %s at 0x%02X not seen\n", known[i].name, known[i].addr);
        }
    }
    Serial.println("=========================\n");
}

// =========================================================================
// SD Card Round-Trip Test
// =========================================================================
void runSDTest() {
    Serial.println("\n===== SD CARD TEST =====");

    SPIClass sdSPI(HSPI);
    sdSPI.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_CS);

    if (!SD.begin(PIN_SD_CS, sdSPI)) {
        Serial.println("  [FAIL] SD.begin() failed. Check card insertion and wiring.");
        Serial.println("=========================\n");
        return;
    }
    Serial.println("  [OK] SD card mounted.");

    uint64_t cardSize = SD.cardSize() / (1024 * 1024);
    Serial.printf("  Card size: %llu MB\n", cardSize);

    const char* testPath = "/diag_test.tmp";
    const char* testPayload = "SecureVault diagnostics round-trip test";

    File wf = SD.open(testPath, FILE_WRITE);
    if (!wf) {
        Serial.println("  [FAIL] Could not open test file for writing.");
        Serial.println("=========================\n");
        return;
    }
    wf.print(testPayload);
    wf.close();
    Serial.println("  [OK] Test file written.");

    File rf = SD.open(testPath, FILE_READ);
    if (!rf) {
        Serial.println("  [FAIL] Could not open test file for reading.");
        Serial.println("=========================\n");
        return;
    }
    String readback = rf.readString();
    rf.close();

    if (readback == testPayload) {
        Serial.println("  [OK] Read-back matches written data.");
    } else {
        Serial.println("  [FAIL] Read-back mismatch!");
        Serial.printf("    Expected: %s\n", testPayload);
        Serial.printf("    Got:      %s\n", readback.c_str());
    }

    SD.remove(testPath);
    Serial.println("  [OK] Test file cleaned up.");
    Serial.println("=========================\n");
}

// =========================================================================
// SD Seek+Write Test (v10.0 -- validates the SVR1 vault format's core
// assumption: that seek() + write() can patch bytes in the MIDDLE of an
// existing file without truncating/appending past what follows).
//
// The original vault.db format only ever wrote sequentially from byte 0
// of a freshly (re)created file, so this behavior was never exercised.
// The new record-oriented format's whole efficiency gain depends on it:
// ADD/UPDATE/DELETE seek to a specific row/data offset inside an
// ALREADY-POPULATED file and overwrite just those bytes, expecting
// everything after the write to survive untouched.
//
// If your Arduino-ESP32 core version opens FILE_WRITE in a mode where
// writes always land at EOF regardless of a prior seek() (some versions
// of the SD/FS library have exhibited this for "a"/"a+"-style modes),
// this test will FAIL, and vault_manager.cpp's _appendRecordToSD /
// _updateRecordOnSD / _purgeRowOnSD will silently corrupt vault.db the
// first time they patch a row that isn't at the end of the file. Run
// this BEFORE trusting the new vault_manager.cpp on real hardware.
// =========================================================================
void runSDSeekWriteTest() {
    Serial.println("\n===== SD SEEK+WRITE TEST (SVR1 format prerequisite) =====");

    SPIClass sdSPI(HSPI);
    sdSPI.begin(PIN_SD_SCK, PIN_SD_MISO, PIN_SD_MOSI, PIN_SD_CS);
    if (!SD.begin(PIN_SD_CS, sdSPI)) {
        Serial.println("  [FAIL] SD.begin() failed. Check card insertion and wiring.");
        Serial.println("===========================================================\n");
        return;
    }

    const char* testPath = "/diag_seek_test.tmp";
    SD.remove(testPath);

    // Step 1: write "AAAAAAAAAA BBBBBBBBBB CCCCCCCCCC" (32 bytes) from
    // scratch -- this part matches what the OLD format always did, and
    // is expected to work regardless.
    const char* original = "AAAAAAAAAA BBBBBBBBBB CCCCCCCCCC";
    File wf = SD.open(testPath, FILE_WRITE);
    if (!wf) {
        Serial.println("  [FAIL] Could not open test file for initial write.");
        Serial.println("===========================================================\n");
        return;
    }
    wf.print(original);
    wf.close();
    Serial.println("  [OK] Wrote 32-byte baseline file.");

    // Step 2: reopen, seek to offset 11 (start of the "BBBBBBBBBB" block),
    // and overwrite just those 10 bytes with "XXXXXXXXXX" -- WITHOUT
    // rewriting the " CCCCCCCCCC" that follows. This is exactly the
    // pattern _updateRecordOnSD/_writeRowToFile/_writeDataEndToFile rely on.
    File pf = SD.open(testPath, FILE_WRITE);
    if (!pf) {
        Serial.println("  [FAIL] Could not reopen test file for the mid-file patch.");
        Serial.println("===========================================================\n");
        return;
    }
    bool seekOk = pf.seek(11);
    size_t written = seekOk ? pf.write((const uint8_t*)"XXXXXXXXXX", 10) : 0;
    pf.flush();
    pf.close();

    if (!seekOk) {
        Serial.println("  [FAIL] File::seek() returned false -- seeking isn't supported at all.");
        Serial.println("===========================================================\n");
        return;
    }
    if (written != 10) {
        Serial.printf("  [FAIL] write() after seek only wrote %u of 10 bytes.\n", (unsigned)written);
        Serial.println("===========================================================\n");
        return;
    }

    // Step 3: read the whole file back and check BOTH that bytes 11-20
    // became "XXXXXXXXXX" AND that the file is still 32 bytes long with
    // " CCCCCCCCCC" intact at the end -- if the write silently truncated
    // the file to 21 bytes (offset 11 + 10 written), that's the failure
    // mode this test exists to catch.
    File rf = SD.open(testPath, FILE_READ);
    if (!rf) {
        Serial.println("  [FAIL] Could not reopen test file for readback.");
        Serial.println("===========================================================\n");
        return;
    }
    size_t finalSize = rf.size();
    String readback = rf.readString();
    rf.close();
    SD.remove(testPath);

    const char* expected = "AAAAAAAAAA XXXXXXXXXX CCCCCCCCCC";
    Serial.printf("  File size after patch: %u bytes (expected 32)\n", (unsigned)finalSize);
    Serial.printf("  Content after patch:   %s\n", readback.c_str());

    if (finalSize == 32 && readback == expected) {
        Serial.println("  [PASS] seek()+write() patches mid-file bytes correctly.");
        Serial.println("  --> The SVR1 incremental ADD/UPDATE/DELETE path is safe to use.");
    } else if (readback.startsWith("AAAAAAAAAA XXXXXXXXXX") && finalSize < 32) {
        Serial.println("  [FAIL] The write TRUNCATED the file at the patch point --");
        Serial.println("         everything after the seek offset was lost.");
        Serial.println("  --> DO NOT use the incremental SD writes in vault_manager.cpp");
        Serial.println("      as-is. _appendRecordToSD/_updateRecordOnSD/_purgeRowOnSD/");
        Serial.println("      _writeRowToFile/_writeDataEndToFile all assume seek()+write()");
        Serial.println("      preserves trailing bytes. This SD/FS library version doesn't.");
        Serial.println("      Options: try opening with the raw mode string \"r+\" instead of");
        Serial.println("      FILE_WRITE, or fall back to Option B (append-only log) instead.");
    } else {
        Serial.println("  [FAIL] Unexpected content -- investigate before trusting either path.");
    }
    Serial.println("===========================================================\n");
}

// =========================================================================
// Audio test (I2S -> ES8311 -> NS4150B speaker)
// =========================================================================
void runI2SToneSweep() {
    Serial.println("\n===== AUDIO TEST (ES8311 + speaker) =====");
    Serial.println("  Run before the normal audio manager initialises.");
    AudioManager a;
    if (!a.begin()) {
        Serial.println("  [FAIL] ES8311/I2S init failed (see [Audio] lines above).");
        Serial.println("=========================================\n");
        return;
    }
    Serial.println("  [OK] codec up. Playing four UI tones...");
    a.play(Tone::KEY_TICK); delay(200);
    a.play(Tone::UNLOCK);   delay(300);
    a.play(Tone::ERROR);    delay(300);
    a.play(Tone::LOCK);     delay(300);
    Serial.println("  [OK] Done. You should have heard tick / rising chirp / low beep / short lock tone.");
    Serial.println("=========================================\n");
}

// =========================================================================
// Side-button dump (BOOT = GPIO0 active LOW, PWR = GPIO10 active HIGH)
// =========================================================================
void runButtonLadderDump() {
    Serial.println("\n===== SIDE BUTTON DUMP =====");
    Serial.println("  Press BOOT and PWR; changes are printed. Runs for 15 seconds.");
    pinMode(BOOT_PIN, INPUT_PULLUP);
    pinMode(PWR_PIN, INPUT);
    int lastBoot = -1, lastPwr = -1;
    uint32_t start = millis();
    while (millis() - start < 15000) {
        int boot = (digitalRead(BOOT_PIN) == LOW) ? 1 : 0;
        int pwr  = (digitalRead(PWR_PIN) == HIGH) ? 1 : 0;
        if (boot != lastBoot || pwr != lastPwr) {
            Serial.printf("  BOOT(GPIO%d)=%s  PWR(GPIO%d)=%s\n", BOOT_PIN, boot ? "PRESSED" : "released",
                          PWR_PIN, pwr ? "PRESSED" : "released");
            lastBoot = boot; lastPwr = pwr;
        }
        delay(10);
    }
    Serial.println("============================\n");
}

// =========================================================================
// Touch dump (FT3168 over I2C)
// =========================================================================
void runTouchRawDump() {
    Serial.println("\n===== TOUCH RAW DUMP (FT3168) =====");
    Serial.println("  Touch the screen; native coords are 0..409 (X) x 0..501 (Y). Runs 15 s.");
    boardI2cBegin();
    pinMode(TP_RESET, OUTPUT);
    digitalWrite(TP_RESET, LOW);  delay(20);
    digitalWrite(TP_RESET, HIGH); delay(60);
    if (!i2cProbe(FT3168_I2C_ADDR)) {
        Serial.println("  [FAIL] FT3168 not found at 0x38.");
        Serial.println("===================================\n");
        return;
    }
    uint8_t id = 0;
    if (i2cReadReg(FT3168_I2C_ADDR, 0xA0, id)) Serial.printf("  Chip ID reg 0xA0 = 0x%02X (0x03 = FT3168)\n", id);

    uint32_t start = millis();
    while (millis() - start < 15000) {
        uint8_t b[5];
        if (i2cReadRegs(FT3168_I2C_ADDR, 0x02, b, sizeof(b))) {
            uint8_t fingers = b[0] & 0x0F;
            if (fingers) {
                int x = ((b[1] & 0x0F) << 8) | b[2];
                int y = ((b[3] & 0x0F) << 8) | b[4];
                Serial.printf("  fingers=%u  X=%4d  Y=%4d   TP_INT=%d\n", fingers, x, y, digitalRead(TP_INT));
            }
        } else {
            Serial.println("  I2C read failed");
        }
        delay(50);
    }
    Serial.println("===================================\n");
}

// =========================================================================
void runAll() {
    Serial.println("\n\n########## SECUREVAULT HARDWARE DIAGNOSTICS ##########\n");
    runI2CScan();
    runSDTest();
    runSDSeekWriteTest();
    runI2SToneSweep();
    runButtonLadderDump();
    runTouchRawDump();
    Serial.println("########## DIAGNOSTICS COMPLETE ##########\n");
}

} // namespace Diagnostics

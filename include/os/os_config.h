#pragma once
// ═══════════════════════════════════════════════════════════════════════════════
//  os_config.h — compile-time policy knobs. Override with -D in platformio.ini.
// ═══════════════════════════════════════════════════════════════════════════════

// ---- device unlock ----
#ifndef OS_CFG_PIN_LEN
#define OS_CFG_PIN_LEN            6        // digits (review decision: 6, not 4)
#endif
#ifndef OS_CFG_PIN_KDF_ITERS
#define OS_CFG_PIN_KDF_ITERS      20000    // PBKDF2-HMAC-SHA256 rounds
#endif
#ifndef OS_CFG_UNLOCK_VOICE
#define OS_CFG_UNLOCK_VOICE       0        // 1 = voice step after the PIN can be set up (needs OsVoiceEngine + OsSpeakerVerifier)
#endif
#ifndef OS_CFG_VOICE_SPEAKER
#define OS_CFG_VOICE_SPEAKER      1        // 0 = no voiceprint check: ANY voice saying "Hi ESP" passes the voice step
#endif
#ifndef OS_CFG_VOICE_TRIES
#define OS_CFG_VOICE_TRIES        3        // listens per PIN entry
#endif
#ifndef OS_CFG_VOICE_PRACTICE
#define OS_CFG_VOICE_PRACTICE     3        // successful practice unlocks before voice can be switched on
#endif
#ifndef OS_CFG_RECOVERY_LEN
#define OS_CFG_RECOVERY_LEN       10       // recovery code digits (10..15)
#endif
#if OS_CFG_RECOVERY_LEN < 10 || OS_CFG_RECOVERY_LEN > 15
#error "OS_CFG_RECOVERY_LEN must be 10..15"
#endif
#ifndef OS_CFG_ENROLL_SAMPLES
#define OS_CFG_ENROLL_SAMPLES     5
#endif
#ifndef OS_CFG_ENROLL_SAMPLE_MS
#define OS_CFG_ENROLL_SAMPLE_MS   3000
#endif
#ifndef OS_CFG_RELOCK_MS
#define OS_CFG_RELOCK_MS          120000   // device re-locks this long after the screen turned off / idle
#endif

// ---- companion link ----
#ifndef OS_CFG_BLE_NAME
#define OS_CFG_BLE_NAME           "VentunoWatch"   // the board scans for this name (watch_sync.py)
#endif
#define OS_CFG_BLE_NAME_STR       "VentunoWatch"   // keep equal to OS_CFG_BLE_NAME (used in a string literal concatenation)
#ifndef OS_CFG_LINK_REQUIRE_ENC
#define OS_CFG_LINK_REQUIRE_ENC   1        // 1 = every Ventuno characteristic needs an encrypted (LE-SC bonded) link
#endif
#ifndef OS_CFG_LINK_REQUIRE_MITM
#define OS_CFG_LINK_REQUIRE_MITM  1        // 1 = pairing needs numeric comparison and the Pair tap. 0 = "Just Works": any
#endif                                     //     device in range can pair silently, as keyboard host too. Applies to ALL BLE.
#ifndef OS_CFG_LINK_ONLY_WHEN_UNLOCKED
#define OS_CFG_LINK_ONLY_WHEN_UNLOCKED 0   // 1 = no data link while the device is locked (privacy-max, no live widgets)
#endif

// ---- data limits (protocol hard limits, see docs/VENTUNO_LINK.md) ----
#define OS_MAX_TASKS              32
#define OS_MAX_ALARMS             32
#define OS_SNAPSHOT_MAX_BYTES     16384     // same as VL_SNAPSHOT_MAX
#define OS_WIDGETS_MAX_BYTES      2048
#define OS_TITLE_MAX              48

// ---- weather staleness: older than this the widget shows a placeholder (never stale-as-current) ----
#ifndef OS_CFG_WEATHER_TTL_S
#define OS_CFG_WEATHER_TTL_S      (3 * 3600)
#endif
// ---- alarms ----
#ifndef OS_CFG_ALARM_MISSED_WINDOW_S
#define OS_CFG_ALARM_MISSED_WINDOW_S (15 * 60)   // ring up to this late, otherwise show "missed"
#endif

// ---- voice notes ----
#define OS_VOICE_RATE             16000
#define OS_VOICE_MAX_SECONDS      60
#define OS_VOICE_CHUNK_BYTES      200      // PCM bytes per VCHUNK (fits MTU 247 with header)

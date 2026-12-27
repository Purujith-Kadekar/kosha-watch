// The watch's vault + serial protocol on stdin/stdout, so the desktop app's
// secureChannel.js can drive the real firmware code.  devsim <sd-dir> <pin>
#include "Arduino.h"
#include "SD.h"
#include "vault_manager.h"
#include "serial_protocol.h"
#include "session_context.h"
#include "sd_manager.h"

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  g_sdRoot = argv[1];
  extern SdManager sd; sd.begin();
  static VaultManager vault; vault.begin();
  static SessionContext ctx;
  static SerialProtocol proto;
  if (!vault.vaultFileExists()) { vault.factoryReset(); if (!vault.setPin(FIRST_BOOT_PIN_SENTINEL, argv[2])) return 3; }
  vault.loadFromSD(argv[2]);
  ctx.setPin(argv[2]);
  proto.begin(vault, &ctx);
  fprintf(stderr, "CODE %s\n", proto.code());
  while (!Serial.eof) {
    if (const char* f = getenv("VT_FAIL_FLAG")) g_sdWriteFail = access(f, F_OK) == 0;   // test hook
    proto.tick();
    if (!Serial.available()) usleep(500);
  }
  proto.end();
  return 0;
}

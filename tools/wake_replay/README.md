# Wake word replay (PC only, not part of the watch firmware)

Runs the real ESP-SR libraries and model with the same AFE settings as `voice_engine_sr.cpp`, on recordings.
If you change the AFE settings there, change `src/main.c` too. It does not model the microphone, I2S or timing.

1. `pio run` in this folder.
2. Get Espressif's QEMU source (tag `esp-develop-9.2.2-20261109`). The released binaries stop with
   IllegalInstruction because they lack `recip0.s` and `rsqrt0.s`, so apply `qemu-s3-fpu.patch` and build
   `qemu-system-xtensa` (`--target-list=xtensa-softmmu`). The patch computes both exactly.
3. Positive control: `test_apps/esp-sr/main/samples/hiesp.h` from espressif/esp-sr, commit ae2b0bb5.
4. `python3 replay.py --qemu .../qemu-system-xtensa --rom .../share/qemu --gains 1,4,16 1.PCM hiesp.h`

Always include the control: a FAIL only means something if the control passes in the same run.

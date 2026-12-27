# Host test harness. Usage:
#   git clone --depth 1 --branch v9.2.2 https://github.com/lvgl/lvgl.git ../lvgl922
#   make LVGL_DIR=../lvgl922 -j4 && mkdir -p shots && ./harness && python3 topng.py
#   (CORNER_R=84 python3 topng.py  previews a larger glass corner radius)
LVGL   := $(LVGL_DIR)
FW     := $(abspath ../..)
STUBS := $(abspath stubs)
CFLAGS := -O1 -g0 -w -DLV_CONF_INCLUDE_SIMPLE -I$(STUBS)/modeinfo_deps -I$(STUBS)/ricmoo_qrcode -I$(FW)/include -I$(LVGL) -I$(LVGL)/src
LVSRC  := $(shell find $(LVGL)/src -name '*.c' -not -path '*/drivers/*' -not -path '*/others/*' -not -path '*/demos/*')
LVOBJ  := $(patsubst $(LVGL)/%.c,obj/lv/%.o,$(LVSRC))
UXC    := $(wildcard $(FW)/src/ux_font_*.c)
UXCOBJ := $(patsubst $(FW)/src/%.c,obj/ux/%.o,$(UXC))
# ux_modeinfo.cpp IS built now: it compiles against the stub headers in
# stubs/modeinfo_deps/ (APModeManager/SerialProtocol) and the vendored ricmoo
# encoder in stubs/ricmoo_qrcode/ — byte-identical to the master checkout the
# device's "ricmoo/QRCode @ ^0.0.1" resolves to. Only ux_port/ux_runtime stay
# excluded (they own the ESP32 display/tick/task plumbing).
UXCPP  := $(filter-out $(FW)/src/ux_port.cpp $(FW)/src/ux_runtime.cpp, $(wildcard $(FW)/src/ux_*.cpp))
QROBJ  := obj/3rd/qrcode.o
SHIM   := host_shim.cpp
UXOBJ  := $(patsubst $(FW)/src/%.cpp,obj/ux/%.o,$(UXCPP))

all: harness
obj/lv/%.o: $(LVGL)/%.c
	@mkdir -p $(dir $@)
	@gcc $(CFLAGS) -c $< -o $@
obj/3rd/qrcode.o: $(STUBS)/ricmoo_qrcode/qrcode.c $(STUBS)/ricmoo_qrcode/qrcode.h
	@mkdir -p $(dir $@)
	@gcc -O2 -w -I$(STUBS)/ricmoo_qrcode -c $< -o $@
obj/ux/%.o: $(FW)/src/%.c
	@mkdir -p $(dir $@)
	@gcc $(CFLAGS) -c $< -o $@
obj/ux/%.o: $(FW)/src/%.cpp $(wildcard $(FW)/include/ux_*.h)
	@mkdir -p $(dir $@)
	@g++ -std=gnu++17 $(CFLAGS) -Wall -Wno-unused -c $< -o $@
obj/harness.o: harness.cpp $(wildcard $(FW)/include/ux_*.h)
	@g++ -std=gnu++17 $(CFLAGS) -c $< -o $@
obj/host_shim.o: host_shim.cpp $(FW)/include/haptic_manager.h
	@g++ -std=gnu++17 $(CFLAGS) -c $< -o $@

harness: $(LVOBJ) $(UXCOBJ) $(UXOBJ) $(QROBJ) obj/harness.o obj/host_shim.o
	@g++ $^ -o $@ -lm
lvgl-only: $(LVOBJ)

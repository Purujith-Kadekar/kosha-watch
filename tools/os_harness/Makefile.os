# WatchOS UI harness (real shell + apps on LVGL, host).   make -f Makefile.os LVGL_DIR=/path/to/lvgl-9.2.2 -j4 && mkdir -p shots && ./os_harness
LVGL   := $(LVGL_DIR)
FW     := $(abspath ../..)
UXH    := $(FW)/tools/ux_harness
STUBS  := $(UXH)/stubs
CFLAGS := -O1 -g0 -w -DLV_CONF_INCLUDE_SIMPLE -DOS_ENABLED=1 -I$(STUBS)/modeinfo_deps -I$(STUBS)/ricmoo_qrcode -I$(FW)/include -I$(LVGL) -I$(LVGL)/src -Ithird_party
LVSRC  := $(shell find $(LVGL)/src -name '*.c' -not -path '*/drivers/*' -not -path '*/others/*' -not -path '*/demos/*')
LVOBJ  := $(patsubst $(LVGL)/%.c,obj/lv/%.o,$(LVSRC))
UXC    := $(wildcard $(FW)/src/ux_font_*.c)
UXCOBJ := $(patsubst $(FW)/src/%.c,obj/ux/%.o,$(UXC))
UXCPP  := $(filter-out $(FW)/src/ux_port.cpp $(FW)/src/ux_runtime.cpp, $(wildcard $(FW)/src/ux_*.cpp))
UXOBJ  := $(patsubst $(FW)/src/%.cpp,obj/ux/%.o,$(UXCPP))
OSCPP  := $(wildcard $(FW)/src/os/*.cpp) $(wildcard $(FW)/src/services/*.cpp) $(wildcard $(FW)/src/apps/*.cpp)
OSOBJ  := $(patsubst $(FW)/src/%.cpp,obj/os/%.o,$(OSCPP))
all: os_harness
obj/lv/%.o: $(LVGL)/%.c
	@mkdir -p $(dir $@)
	@gcc $(CFLAGS) -c $< -o $@
obj/ux/%.o: $(FW)/src/%.c
	@mkdir -p $(dir $@)
	@gcc $(CFLAGS) -c $< -o $@
obj/ux/%.o: $(FW)/src/%.cpp $(wildcard $(FW)/include/ux_*.h)
	@mkdir -p $(dir $@)
	@g++ -std=gnu++17 $(CFLAGS) -Wall -Wno-unused -c $< -o $@
obj/os/%.o: $(FW)/src/%.cpp $(wildcard $(FW)/include/os/*.h) $(wildcard $(FW)/include/ux_*.h)
	@mkdir -p $(dir $@)
	@g++ -std=gnu++17 $(CFLAGS) -Wall -Wno-unused -Wno-sign-compare -c $< -o $@
obj/qr.o: $(STUBS)/ricmoo_qrcode/qrcode.c
	@mkdir -p obj
	@gcc -O2 -w -I$(STUBS)/ricmoo_qrcode -c $< -o $@
obj/host_shim.o: $(UXH)/host_shim.cpp
	@mkdir -p obj
	@g++ -std=gnu++17 $(CFLAGS) -c $< -o $@
obj/os_port_host.o: os_port_host.cpp
	@mkdir -p obj
	@g++ -std=gnu++17 $(CFLAGS) -c $< -o $@
obj/os_harness.o: os_harness.cpp harness_core.inc mock_backend.inc board_sim.h
	@mkdir -p obj
	@g++ -std=gnu++17 $(CFLAGS) -c $< -o $@
os_harness: $(LVOBJ) $(UXCOBJ) $(UXOBJ) $(OSOBJ) obj/qr.o obj/host_shim.o obj/os_port_host.o obj/os_harness.o
	@g++ $^ -o $@ -lm
